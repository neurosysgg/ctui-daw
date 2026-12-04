#define _DEFAULT_SOURCE /* strcasecmp, strdup, DT_* */

#include "folder.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "analysis/yin.h"

#include "import/sfz/sfz.h"
#include "io/audio.h"
#include "os/os.h"
#include "sample_load.h"

/* --- names --------------------------------------------------------------- */

static int all_digits(const char *s) {
  if (!*s) {
    return 0;
  }
  for (; *s; s++) {
    if (!isdigit((unsigned char)*s)) {
      return 0;
    }
  }
  return 1;
}

/* "v3", "vel3", "#3": 3 */
static int layer_of(const char *t) {
  if (t[0] == '#' && all_digits(t + 1)) {
    return atoi(t + 1);
  }
  if ((t[0] == 'v' || t[0] == 'V') && all_digits(t + 1)) {
    return atoi(t + 1);
  }
  if (!strncasecmp(t, "vel", 3) && all_digits(t + 3)) {
    return atoi(t + 3);
  }
  return -1;
}

/* a dynamic's word, its place among them (1 the softest); -1 none */
static int dynamic_of(const char *t) {
  static const char *const WORDS[] = {"ppp", "pp", "p",  "mp",
                                      "mf",  "f",  "ff", "fff"};
  for (int i = 0; i < 8; i++) {
    if (!strcmp(t, WORDS[i])) {
      return i + 1;
    }
  }
  return !strcasecmp(t, "subtle")                            ? 1
         : !strcasecmp(t, "soft")                            ? 2
         : !strcasecmp(t, "medium") || !strcasecmp(t, "med") ? 5
         : !strcasecmp(t, "hard") || !strcasecmp(t, "loud")  ? 7
                                                             : -1;
}

static int rr_of(const char *t) {
  return !strncasecmp(t, "rr", 2) && all_digits(t + 2) ? atoi(t + 2) : -1;
}

/* a note as a token of its own: a letter, an accidental, an octave */
static int note_of(const char *t) {
  size_t n = strlen(t);
  if (n < 2 || n > 4 || !strchr("ABCDEFGabcdefg", t[0])) {
    return -1;
  }
  size_t i = 1;
  if (t[i] == '#' || t[i] == 'b' || t[i] == 's') {
    i++;
  }
  if (t[i] == '-') {
    i++;
  }
  if (!all_digits(t + i) || strlen(t + i) != 1) {
    return -1;
  }
  char v[8];
  snprintf(v, sizeof v, "%s", t);
  if (v[1] == 's') {
    v[1] = '#';
  }
  return daw_sfz_note(v);
}

void daw_folder_name(const char *file, DAW_FOLDER_NAME *out) {
  memset(out, 0, sizeof(*out));
  out->layer = out->rr = out->note = out->index = -1;
  char buf[256];
  snprintf(buf, sizeof buf, "%s", file);
  char *dot = strrchr(buf, '.');
  if (dot && dot != buf) {
    *dot = '\0';
  }
  /* the tokens, between spaces, underscores, dashes and brackets (a
   * dash before a digit stays: an octave's sign) */
  char *tok[32];
  int n = 0;
  for (char *p = buf; *p && n < 32;) {
    while (*p && (strchr(" _()[]", *p) ||
                  (*p == '-' && !isdigit((unsigned char)p[1])))) {
      *p++ = '\0';
    }
    if (!*p) {
      break;
    }
    tok[n++] = p;
    while (*p && !strchr(" _()[]", *p) &&
           !(*p == '-' && p > buf && !isdigit((unsigned char)p[1]))) {
      p++;
    }
  }
  int used[32] = {0}, dynamic = -1, padded = -1;
  for (int i = 0; i < n; i++) {
    int x;
    if (i > 0 && (x = dynamic_of(tok[i])) >= 0) {
      dynamic = x;
      used[i] = 1;
      /* "hatclosed 10 soft": the number before the word its layer's */
      if (i > 1 && all_digits(tok[i - 1])) {
        padded = atoi(tok[i - 1]);
        used[i - 1] = 1;
      }
    } else if (i > 0 && tok[i][0] == '0' && tok[i][1] && all_digits(tok[i])) {
      padded = atoi(tok[i]); /* "03": a layer's number, zero-padded */
      used[i] = 1;
    } else if ((x = layer_of(tok[i])) >= 0) {
      out->layer = x;
      used[i] = 1;
    } else if ((x = rr_of(tok[i])) >= 0) {
      out->rr = x;
      used[i] = 1;
    } else if ((x = note_of(tok[i])) >= 0) {
      out->note = x;
      used[i] = 1;
    }
  }
  /* layers by a padded number, else by a dynamic's word */
  if (out->layer < 0) {
    out->layer = padded >= 0 ? padded : dynamic;
  }
  /* the last token a number: an index */
  for (int i = n - 1; i >= 0; i--) {
    if (used[i]) {
      continue;
    }
    if (all_digits(tok[i]) && i > 0) {
      out->index = atoi(tok[i]);
      used[i] = 1;
    }
    break;
  }
  size_t o = 0;
  for (int i = 0; i < n; i++) {
    if (used[i]) {
      continue;
    }
    int w = snprintf(out->sound + o, sizeof out->sound - o, "%s%s",
                     o ? " " : "", tok[i]);
    if (w < 0 || (size_t)w >= sizeof out->sound - o) {
      break;
    }
    o += (size_t)w;
  }
}

/* --- General MIDI's drum notes ---------------------------------------------
 */

/* the kinds of drum sound, most specific word first (a "snare rim" is a
 * rim, an "hh open" an open hat); rank: who gets their note first */
static const struct {
  const char *word;
  int rank;
  int notes[6];
} KINDS[] = {
    {"rim", 6, {40, 37}},     {"side", 6, {37}},
    {"closed", 2, {42}},      {"chh", 2, {42}},
    {"open", 3, {46}},        {"ohh", 3, {46}},
    {"pedal", 4, {44}},       {"half", 9, {46, 44}},
    {"floor", 5, {43, 41}},   {"high tom", 5, {50, 48}},
    {"hi tom", 5, {50, 48}},  {"mid tom", 5, {47, 45}},
    {"med tom", 5, {47, 45}}, {"low tom", 5, {45, 43}},
    {"clap", 6, {39}},        {"crash", 7, {49, 57}},
    {"ride", 7, {51, 59}},    {"splash", 8, {55}},
    {"china", 8, {52}},       {"cowbell", 8, {56}},
    {"tamb", 8, {54}},        {"shaker", 8, {70}},
    {"maraca", 8, {70}},      {"kick", 0, {36, 35}},
    {"bd", 0, {36, 35}},      {"snare", 1, {38, 40}},
    {"sd", 1, {38, 40}},      {"tom", 5, {50, 48, 47, 45, 43, 41}},
    {"hat", 2, {42, 46, 44}}, {"hh", 2, {42, 46, 44}},
    {"cymbal", 7, {49, 57}},
};

#define N_KINDS (int)(sizeof KINDS / sizeof *KINDS)

static void lower(char *dst, size_t cap, const char *src) {
  size_t i = 0;
  for (; src[i] && i + 1 < cap; i++) {
    dst[i] = (char)tolower((unsigned char)src[i]);
  }
  dst[i] = '\0';
}

/* the kind a sound's name is, -1 none */
static int kind_of(const char *sound) {
  char s[128];
  lower(s, sizeof s, sound);
  for (int k = 0; k < N_KINDS; k++) {
    if (strstr(s, KINDS[k].word)) {
      return k;
    }
  }
  return -1;
}

static int free_note(unsigned char used[128]) {
  for (int note = 36; note < 128; note++) {
    if (!used[note]) {
      used[note] = 1;
      return note;
    }
  }
  return 127;
}

int daw_folder_gm_note(const char *sound, unsigned char used[128]) {
  int k = kind_of(sound);
  for (int j = 0; k >= 0 && j < 6 && KINDS[k].notes[j]; j++) {
    int note = KINDS[k].notes[j];
    if (!used[note]) {
      used[note] = 1;
      return note;
    }
  }
  return free_note(used);
}

/* --- the folder ------------------------------------------------------------
 */

typedef struct {
  char *path;
  DAW_FOLDER_NAME name;
  DAW_SAMPLE *s;
  int root; /* the instrument's, found */
} ENTRY;

static int by_path(const void *a, const void *b) {
  return strcmp(((const ENTRY *)a)->path, ((const ENTRY *)b)->path);
}

/* YIN on three stretches of the sample past its attack, the note two
 * of them agree on (or the one read); -1 when unclear (a drum, noise) */
static int yin_root(const DAW_SAMPLE *s) {
  static float mono[16384], scratch[192000 / 25 + 2];
  const uint32_t rate = s->rate;
  const uint32_t n = 8192 * (rate > 48000 ? 2 : 1);
  if (rate > 192000) {
    return -1;
  }
  int got[3], ng = 0;
  for (int k = 0; k < 3; k++) {
    uint64_t start = rate / 20 + (uint64_t)k * n;
    if (start + n > s->frame_count) {
      break;
    }
    for (uint32_t i = 0; i < n; i++) {
      const float *f = s->frames + (start + i) * s->channels;
      mono[i] = s->channels == 2 ? 0.5f * (f[0] + f[1]) : f[0];
    }
    float ap;
    float hz = udsp_yin(mono, n, rate, 25.0f, 4200.0f, 0.2f, scratch, &ap);
    if (hz > 0.0f && ap < 0.3f) {
      got[ng++] = udsp_yin_note(hz, NULL);
    }
  }
  for (int i = 0; i < ng; i++) {
    for (int j = i + 1; j < ng; j++) {
      if (got[i] == got[j]) {
        return got[i];
      }
    }
  }
  return ng == 1 ? got[0] : -1;
}

static int cmp_int(const void *a, const void *b) {
  return *(const int *)a - *(const int *)b;
}

static int median(int *x, int n) {
  qsort(x, (size_t)n, sizeof(int), cmp_int);
  return x[n / 2];
}

static int by_index(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a, *y = *(ENTRY *const *)b;
  return x->name.index - y->name.index;
}

/* the roots of an instrument's files (see folder.h): 's', 'y', 'n' */
static int find_roots(ENTRY *e, int n) {
  int have_smpl = 1, have_note = 1, have_index = 1, distinct = 0;
  for (int i = 0; i < n; i++) {
    have_smpl &= e[i].s->has_root;
    have_note &= e[i].name.note >= 0;
    have_index &= e[i].name.index >= 0;
    distinct |= e[i].s->root != e[0].s->root;
  }
  /* the same root in every file of several is a writer's default (FL
   * Studio's packs say 60 throughout where they don't know), not roots */
  if (have_smpl && (n == 1 || distinct)) {
    for (int i = 0; i < n; i++) {
      e[i].root = e[i].s->root;
    }
    return 's';
  }
  int *yin = malloc((size_t)n * sizeof(int)),
      *diff = malloc((size_t)n * sizeof(int));
  ENTRY **ord = malloc((size_t)n * sizeof(*ord));
  if (!yin || !diff || !ord) {
    free(yin);
    free(diff);
    free(ord);
    for (int i = 0; i < n; i++) {
      e[i].root = 60;
    }
    return 'n';
  }
  int ny = 0;
  for (int i = 0; i < n; i++) {
    yin[i] = yin_root(e[i].s);
    ny += yin[i] >= 0;
  }
  const int from = ny * 2 >= n ? 'y' : 'n';
  if (have_note) {
    /* the named notes: their pitch class certain, the octave's
     * convention the one YIN agrees with */
    int nd = 0;
    for (int i = 0; i < n; i++) {
      if (yin[i] >= 0) {
        diff[nd++] = yin[i] - e[i].name.note;
      }
    }
    int off = nd ? median(diff, nd) : 0;
    off = (off >= 0 ? off + 6 : off - 6) / 12 * 12;
    for (int i = 0; i < n; i++) {
      int r = e[i].name.note + off;
      e[i].root = r < 0 ? 0 : (r > 127 ? 127 : r);
    }
  } else if (have_index) {
    /* the numbers are the order: an octave slip of YIN's (a piano's
     * inharmonic bass) put back above the note before; a file it can't
     * read placed between its neighbours */
    for (int i = 0; i < n; i++) {
      ord[i] = &e[i];
      ord[i]->root = yin[i];
    }
    qsort(ord, (size_t)n, sizeof(*ord), by_index);
    /* the step from one file to the next: the median of YIN's (its
     * octave slips are outliers to it), then each read put in the
     * octave nearest where that step says it should be */
    int nd = 0, last = -1;
    for (int i = 0; i < n; i++) {
      if (ord[i]->root >= 0) {
        if (last >= 0) {
          diff[nd++] = (ord[i]->root - ord[last]->root) / (i - last);
        }
        last = i;
      }
    }
    const int step = nd ? median(diff, nd) : 1;
    int prev = -1;
    for (int i = 0; i < n; i++) {
      int r = ord[i]->root;
      if (r < 0) {
        continue;
      }
      if (prev >= 0) {
        const int want = ord[prev]->root + step * (i - prev);
        int best = r;
        for (int o = -24; o <= 24; o += 12) {
          int c = r + o;
          if (c >= 0 && c <= 127 && abs(c - want) < abs(best - want)) {
            best = c;
          }
        }
        r = best;
      }
      ord[i]->root = r;
      prev = i;
    }
    for (int i = 0; i < n; i++) {
      if (ord[i]->root >= 0) {
        continue;
      }
      int lo = i - 1, hi = i + 1;
      while (lo >= 0 && ord[lo]->root < 0) {
        lo--;
      }
      while (hi < n && ord[hi]->root < 0) {
        hi++;
      }
      int r;
      if (lo >= 0 && hi < n) {
        r = ord[lo]->root +
            (ord[hi]->root - ord[lo]->root) * (i - lo) / (hi - lo);
      } else if (lo >= 0) {
        r = ord[lo]->root + (i - lo);
      } else if (hi < n) {
        r = ord[hi]->root - (hi - i);
      } else {
        /* nothing read: 88 from 1 a piano from A0, else from C3 */
        r = (n == 88 && ord[0]->name.index == 1 ? 20
                                                : 60 - ord[0]->name.index) +
            ord[i]->name.index;
      }
      ord[i]->root = r < 0 ? 0 : (r > 127 ? 127 : r);
    }
  } else {
    for (int i = 0; i < n; i++) {
      e[i].root = yin[i] >= 0 ? yin[i] : 60;
    }
  }
  free(yin);
  free(diff);
  free(ord);
  return from;
}

static int cmp_layer(const ENTRY *a, const ENTRY *b) {
  return a->name.layer - b->name.layer;
}

/* the velocity range of layer k of n (1..127 split evenly) */
static void layer_range(int k, int n, uint8_t *lo, uint8_t *hi) {
  *lo = (uint8_t)(1 + 127 * k / n);
  *hi = (uint8_t)(127 * (k + 1) / n);
}

/* regions for the files in set (all of one key, or one pad): layers by
 * their numbers, turns as round robins */
static int add_layers(DAW_KEYMAP *k, ENTRY **set, int n, uint8_t lokey,
                      uint8_t hikey, int root, int one_shot) {
  /* the distinct layers, in order */
  int layers[64], nl = 0;
  for (int i = 0; i < n; i++) {
    int l = set[i]->name.layer, seen = 0;
    for (int j = 0; j < nl; j++) {
      seen |= layers[j] == l;
    }
    if (!seen && nl < 64) {
      layers[nl++] = l;
    }
  }
  qsort(layers, (size_t)nl, sizeof(int), cmp_int);
  for (int li = 0; li < nl; li++) {
    ENTRY *turns[64];
    int nt = 0;
    for (int i = 0; i < n && nt < 64; i++) {
      if (set[i]->name.layer == layers[li]) {
        turns[nt++] = set[i];
      }
    }
    for (int t = 0; t < nt; t++) {
      DAW_REGION *r = daw_keymap_region(k, turns[t]->s);
      if (!r) {
        return 0;
      }
      r->lokey = lokey;
      r->hikey = hikey;
      r->root = (uint8_t)root;
      layer_range(li, nl, &r->lovel, &r->hivel);
      r->seq_length = (uint32_t)(nt < 255 ? nt : 255);
      r->seq_position = (uint32_t)(t + 1);
      if (one_shot) {
        r->loop_mode = DAW_LOOP_ONE_SHOT;
      } else if (turns[t]->s->has_loop) {
        r->loop_mode = DAW_LOOP_CONTINUOUS;
        r->loop_start = turns[t]->s->loop_start;
        r->loop_end = turns[t]->s->loop_end;
      }
    }
  }
  return 1;
}

/* within a group, turns in order: by rr, then the name */
static int cmp_turn(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a, *y = *(ENTRY *const *)b;
  if (x->name.layer != y->name.layer) {
    return cmp_layer(x, y);
  }
  if (x->name.rr != y->name.rr) {
    return x->name.rr - y->name.rr;
  }
  return strcmp(x->path, y->path);
}

static int cmp_root(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a, *y = *(ENTRY *const *)b;
  return x->root != y->root ? x->root - y->root : cmp_turn(a, b);
}

static const char *base_of(const char *path) {
  const char *s = strrchr(path, '/');
  return s ? s + 1 : path;
}

static int instrument(DAW_PROJECT *p, const char *name, ENTRY *e, int n,
                      DAW_FOLDER *out) {
  out->kind = DAW_FOLDER_INSTRUMENT;
  out->roots_from = find_roots(e, n);
  ENTRY **ord = malloc((size_t)n * sizeof(*ord));
  DAW_KEYMAP *k = ord ? daw_keymap_add(p, name) : NULL;
  if (!k) {
    free(ord);
    return 0;
  }
  for (int i = 0; i < n; i++) {
    ord[i] = &e[i];
  }
  qsort(ord, (size_t)n, sizeof(*ord), cmp_root);
  int ok = 1;
  for (int i = 0; i < n && ok;) {
    int j = i;
    while (j < n && ord[j]->root == ord[i]->root) {
      j++;
    }
    int prev = i > 0 ? ord[i - 1]->root : -1;
    int next = j < n ? ord[j]->root : 128;
    int root = ord[i]->root;
    uint8_t lo = (uint8_t)(prev < 0 ? 0 : (prev + root) / 2 + 1);
    uint8_t hi = (uint8_t)(next > 127 ? 127 : (root + next) / 2);
    ok = add_layers(k, ord + i, j - i, lo, hi, root, 0);
    i = j;
  }
  free(ord);
  out->map = k;
  return ok;
}

static int by_note(const void *a, const void *b) {
  return ((const DAW_FOLDER_PAD *)a)->note - ((const DAW_FOLDER_PAD *)b)->note;
}

/* a kit's pad: a sound and its number ("crash 2" isn't "crash 1"'s
 * round robin) */
static int same_pad(const ENTRY *a, const ENTRY *b) {
  return !strcmp(a->name.sound, b->name.sound) &&
         a->name.index == b->name.index;
}

/* a sound's numbers as its layers ("kick 03" .. "kick 27") when nothing
 * else tells its files apart: no layer tokens beside them and three or
 * more of them; else they're sounds of their own ("crash 1 v1", "crash 2
 * v1"; or just two) */
static void numbers_as_layers(ENTRY *e, int n) {
  for (int i = 0; i < n; i++) {
    int both = 0, numbers = 0;
    for (int j = 0; j < n; j++) {
      if (strcmp(e[j].name.sound, e[i].name.sound)) {
        continue;
      }
      both |= e[j].name.index >= 0 && e[j].name.layer >= 0;
      numbers += e[j].name.index >= 0 || e[j].name.layer >= 0;
    }
    if (!both && numbers >= 3) {
      for (int j = 0; j < n; j++) {
        if (!strcmp(e[j].name.sound, e[i].name.sound) && e[j].name.index >= 0) {
          e[j].name.layer = e[j].name.index;
          e[j].name.index = -1;
        }
      }
    }
  }
}

static int kit(DAW_PROJECT *p, ENTRY *e, int n, DAW_FOLDER *out) {
  out->kind = DAW_FOLDER_KIT;
  numbers_as_layers(e, n);
  ENTRY **set = malloc((size_t)n * sizeof(*set));
  int *done = calloc((size_t)n, sizeof(int));
  out->pads = calloc((size_t)n, sizeof(*out->pads));
  int ok = set && done && out->pads;
  for (int i = 0; i < n && ok; i++) {
    if (done[i]) {
      continue;
    }
    int ns = 0;
    for (int j = i; j < n; j++) {
      if (!done[j] && same_pad(&e[j], &e[i])) {
        set[ns++] = &e[j];
        done[j] = 1;
      }
    }
    qsort(set, (size_t)ns, sizeof(*set), cmp_turn);
    char name[160];
    const char *sound =
        e[i].name.sound[0] ? e[i].name.sound : base_of(e[i].path);
    if (e[i].name.index >= 0) {
      snprintf(name, sizeof name, "%s %d", sound, e[i].name.index);
    } else {
      snprintf(name, sizeof name, "%s", sound);
    }
    DAW_KEYMAP *k = daw_keymap_add(p, name);
    ok = k && add_layers(k, set, ns, 0, 127, 60, 1);
    if (ok) {
      out->pads[out->n_pads].map = k;
      out->pads[out->n_pads].note = -1;
      out->n_pads++;
    }
  }
  /* the notes: the kinds by rank (a kick before a half-open hat), the
   * sounds of no kind after them all */
  unsigned char used[128] = {0};
  for (int rank = 0; rank <= 9 && ok; rank++) {
    for (size_t i = 0; i < out->n_pads; i++) {
      int k = kind_of(out->pads[i].map->name);
      if (k >= 0 && KINDS[k].rank == rank && out->pads[i].note < 0) {
        for (int j = 0; j < 6 && KINDS[k].notes[j]; j++) {
          if (!used[KINDS[k].notes[j]]) {
            out->pads[i].note = KINDS[k].notes[j];
            used[out->pads[i].note] = 1;
            break;
          }
        }
      }
    }
  }
  for (size_t i = 0; i < out->n_pads && ok; i++) {
    if (out->pads[i].note < 0) {
      out->pads[i].note = free_note(used);
    }
  }
  if (out->n_pads) {
    qsort(out->pads, out->n_pads, sizeof(*out->pads), by_note);
  }
  free(set);
  free(done);
  return ok;
}

int daw_folder_load(DAW_PROJECT *p, const char *dir, uint64_t head,
                    DAW_FOLDER *out, char *err, size_t errlen) {
  memset(out, 0, sizeof(*out));
  DAW_OS_DIR *d = daw_os_opendir(dir);
  if (!d) {
    snprintf(err, errlen, "%s: can't open it", dir);
    return 0;
  }
  ENTRY *e = NULL;
  size_t n = 0, cap = 0;
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (de->d_name[0] == '.' || !daw_audio_is_audio(de->d_name)) {
      continue;
    }
    if (n == cap) {
      cap = cap ? cap * 2 : 64;
      ENTRY *ne = realloc(e, cap * sizeof(*e));
      if (!ne) {
        break;
      }
      e = ne;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
    e[n].path = strdup(path);
    if (e[n].path) {
      daw_folder_name(de->d_name, &e[n].name);
      n++;
    }
  }
  daw_os_closedir(d);
  if (n) { /* e is NULL for a folder without audio: qsort wants an array */
    qsort(e, n, sizeof(*e), by_path);
  }
  out->files = n;
  /* the samples; those that won't read left out */
  size_t m = 0;
  char why[256];
  for (size_t i = 0; i < n; i++) {
    e[i].s = daw_sample_load(p, e[i].path, head, why, sizeof why);
    if (e[i].s) {
      e[m++] = e[i];
    } else {
      free(e[i].path);
    }
  }
  out->missing = n - m;
  int ok = m > 0;
  if (!ok) {
    snprintf(err, errlen, "%s: %s", dir,
             n ? "none of its audio files would read" : "no audio files in it");
  } else {
    /* one sound, or all named by notes: an instrument */
    int one = 1, notes = 1;
    for (size_t i = 0; i < m; i++) {
      one &= !strcmp(e[i].name.sound, e[0].name.sound);
      notes &= e[i].name.note >= 0;
    }
    const char *name = base_of(dir);
    ok = one || notes ? instrument(p, name[0] ? name : dir, e, (int)m, out)
                      : kit(p, e, (int)m, out);
    /* where each keymap came from, to load it again (a preset) */
    if (ok && out->map) {
      ok = daw_keymap_source(out->map, DAW_KEYMAP_FOLDER, dir);
    }
    for (size_t i = 0; ok && i < out->n_pads; i++) {
      ok = daw_keymap_source(out->pads[i].map, DAW_KEYMAP_KIT, dir);
    }
    if (!ok) {
      snprintf(err, errlen, "%s: out of memory", dir);
    }
  }
  for (size_t i = 0; i < m; i++) {
    free(e[i].path);
  }
  free(e);
  if (!ok) {
    daw_folder_free(out);
  }
  return ok;
}

void daw_folder_free(DAW_FOLDER *f) {
  free(f->pads);
  f->pads = NULL;
  f->n_pads = 0;
}

DAW_DEVICE *daw_sampler_add(DAW_CHAIN *c, const DAW_KEYMAP *k) {
  DAW_DEVICE *d = daw_chain_add(c, "daw.sampler");
  if (!d) {
    return NULL;
  }
  d->data = k;
  /* SFZ's times in seconds, the knobs' in ms */
  if (k->attack >= 0.0f) {
    daw_device_set(d, "attack", k->attack * 1000.0f);
  }
  if (k->decay >= 0.0f) {
    daw_device_set(d, "decay", k->decay * 1000.0f);
  }
  if (k->sustain >= 0.0f) {
    daw_device_set(d, "sustain", k->sustain);
  }
  if (k->release >= 0.0f) {
    daw_device_set(d, "release", k->release * 1000.0f);
  }
  return d;
}

DAW_DEVICE *daw_folder_add_device(DAW_CHAIN *c, const DAW_FOLDER *f) {
  if (f->kind == DAW_FOLDER_INSTRUMENT) {
    return daw_sampler_add(c, f->map);
  }
  DAW_DEVICE *rack = daw_chain_add(c, DAW_DRUM_RACK);
  for (size_t i = 0; rack && i < f->n_pads; i++) {
    const DAW_FOLDER_PAD *pad = &f->pads[i];
    DAW_CHAIN *ch = daw_rack_add_pad(rack, pad->map->name, (uint8_t)pad->note);
    if (!ch || !daw_sampler_add(ch, pad->map)) {
      return NULL;
    }
    ch->choke = pad->note == 42 || pad->note == 44 || pad->note == 46 ? 1 : 0;
  }
  return rack;
}

DAW_KEYMAP *daw_folder_single(DAW_PROJECT *p, const char *path, uint64_t head,
                              int one_shot, char *err, size_t errlen) {
  DAW_SAMPLE *s = daw_sample_load(
      p, path, head == DAW_SAMPLE_HEAD ? DAW_SAMPLE_ONE_FILE : head, err,
      errlen);
  if (!s) {
    return NULL;
  }
  DAW_FOLDER_NAME n;
  daw_folder_name(base_of(path), &n);
  DAW_KEYMAP *k = daw_keymap_add(p, n.sound[0] ? n.sound : base_of(path));
  DAW_REGION *r = k ? daw_keymap_region(k, s) : NULL;
  if (!r || !daw_keymap_source(k, one_shot ? DAW_KEYMAP_PAD : DAW_KEYMAP_FILE,
                               path)) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  if (one_shot) {
    r->loop_mode = DAW_LOOP_ONE_SHOT;
    return k;
  }
  int root = s->has_root ? s->root : yin_root(s);
  r->root = (uint8_t)(root >= 0 ? root : 60);
  if (s->has_loop) {
    r->loop_mode = DAW_LOOP_CONTINUOUS;
    r->loop_start = s->loop_start;
    r->loop_end = s->loop_end;
  }
  return k;
}
