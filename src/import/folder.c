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

static int all_digits(const char *text) {
  if (!*text) {
    return 0;
  }

  for (; *text; text++) {
    if (!isdigit((unsigned char)*text)) {
      return 0;
    }
  }

  return 1;
}

/* "v3", "vel3", "#3": 3 */
static int layer_of(const char *text) {
  if (text[0] == '#' && all_digits(text + 1)) {
    return atoi(text + 1);
  }

  if ((text[0] == 'v' || text[0] == 'V') && all_digits(text + 1)) {
    return atoi(text + 1);
  }

  if (!strncasecmp(text, "vel", 3) && all_digits(text + 3)) {
    return atoi(text + 3);
  }

  return -1;
}

/* a dynamic's word, its place among them (1 the softest); -1 none */
static int dynamic_of(const char *text) {
  static const char *const WORDS[] = {"ppp", "pp", "p",  "mp",
                                      "mf",  "f",  "ff", "fff"};
  for (int i = 0; i < 8; i++) {
    if (!strcmp(text, WORDS[i])) {
      return i + 1;
    }
  }

  return !strcasecmp(text, "subtle")                               ? 1
         : !strcasecmp(text, "soft")                               ? 2
         : !strcasecmp(text, "medium") || !strcasecmp(text, "med") ? 5
         : !strcasecmp(text, "hard") || !strcasecmp(text, "loud")  ? 7
                                                                   : -1;
}

static int rr_of(const char *text) {
  return !strncasecmp(text, "rr", 2) && all_digits(text + 2) ? atoi(text + 2)
                                                             : -1;
}

/* a note as a token of its own: a letter, an accidental, an octave */
static int note_of(const char *text) {
  size_t len = strlen(text);
  if (len < 2 || len > 4 || !strchr("ABCDEFGabcdefg", text[0])) {
    return -1;
  }

  size_t i = 1;
  if (text[i] == '#' || text[i] == 'b' || text[i] == 's') {
    i++;
  }

  if (text[i] == '-') {
    i++;
  }

  if (!all_digits(text + i) || strlen(text + i) != 1) {
    return -1;
  }

  char value[8];
  snprintf(value, sizeof value, "%s", text);

  if (value[1] == 's') {
    value[1] = '#';
  }

  return daw_sfz_note(value);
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
  int count = 0;

  for (char *cur = buf; *cur && count < 32;) {
    while (*cur && (strchr(" _()[]", *cur) ||
                    (*cur == '-' && !isdigit((unsigned char)cur[1])))) {
      *cur++ = '\0';
    }

    if (!*cur) {
      break;
    }

    tok[count++] = cur;
    while (*cur && !strchr(" _()[]", *cur) &&
           !(*cur == '-' && cur > buf && !isdigit((unsigned char)cur[1]))) {
      cur++;
    }
  }

  int used[32] = {0};
  int dynamic = -1;
  int padded = -1;

  for (int i = 0; i < count; i++) {
    int x;
    if (i > 0 && (x = dynamic_of(tok[i])) >= 0) {
      dynamic = x;
      used[i] = 1;

      /* "hatclosed 10 soft": the number before the word its layer's */
      if (i > 1 && all_digits(tok[i - 1])) {
        padded = atoi(tok[i - 1]);
        used[i - 1] = 1;
      }
    }

    else if (i > 0 && tok[i][0] == '0' && tok[i][1] && all_digits(tok[i])) {
      padded = atoi(tok[i]); /* "03": a layer's number, zero-padded */
      used[i] = 1;
    }

    else if ((x = layer_of(tok[i])) >= 0) {
      out->layer = x;
      used[i] = 1;
    }

    else if ((x = rr_of(tok[i])) >= 0) {
      out->rr = x;
      used[i] = 1;
    }

    else if ((x = note_of(tok[i])) >= 0) {
      out->note = x;
      used[i] = 1;
    }
  }

  /* layers by a padded number, else by a dynamic's word */
  if (out->layer < 0) {
    out->layer = padded >= 0 ? padded : dynamic;
  }

  /* the last token a number: an index */
  for (int i = count - 1; i >= 0; i--) {
    if (used[i]) {
      continue;
    }

    if (all_digits(tok[i]) && i > 0) {
      out->index = atoi(tok[i]);
      used[i] = 1;
    }

    break;
  }

  size_t off = 0;
  for (int i = 0; i < count; i++) {
    if (used[i]) {
      continue;
    }

    int w = snprintf(out->sound + off, sizeof out->sound - off, "%s%s",
                     off ? " " : "", tok[i]);
    if (w < 0 || (size_t)w >= sizeof out->sound - off) {
      break;
    }

    off += (size_t)w;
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
  char text[128];
  lower(text, sizeof text, sound);

  for (int k = 0; k < N_KINDS; k++) {
    if (strstr(text, KINDS[k].word)) {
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
  int idx = kind_of(sound);
  for (int j = 0; idx >= 0 && j < 6 && KINDS[idx].notes[j]; j++) {
    int note = KINDS[idx].notes[j];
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
static int yin_root(const DAW_SAMPLE *sample) {
  static float mono[16384];
  static float scratch[192000 / 25 + 2];
  const uint32_t rate = sample->rate;
  const uint32_t count = 8192 * (rate > 48000 ? 2 : 1);

  if (rate > 192000) {
    return -1;
  }

  int got[3];
  int ng = 0;

  for (int k = 0; k < 3; k++) {
    uint64_t start = rate / 20 + (uint64_t)k * count;
    if (start + count > sample->frame_count) {
      break;
    }

    for (uint32_t i = 0; i < count; i++) {
      const float *frame = sample->frames + (start + i) * sample->channels;
      mono[i] = sample->channels == 2 ? 0.5f * (frame[0] + frame[1]) : frame[0];
    }

    float ap;
    float hz = udsp_yin(mono, count, rate, 25.0f, 4200.0f, 0.2f, scratch, &ap);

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

static int median(int *x, int count) {
  qsort(x, (size_t)count, sizeof(int), cmp_int);
  return x[count / 2];
}

static int by_index(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a;
  const ENTRY *y = *(ENTRY *const *)b;
  return x->name.index - y->name.index;
}

/* the roots of an instrument's files (see folder.h): 's', 'y', 'n' */
static int find_roots(ENTRY *entry, int count) {
  int have_smpl = 1;
  int have_note = 1;
  int have_index = 1;
  int distinct = 0;

  for (int i = 0; i < count; i++) {
    have_smpl &= entry[i].s->has_root;
    have_note &= entry[i].name.note >= 0;
    have_index &= entry[i].name.index >= 0;
    distinct |= entry[i].s->root != entry[0].s->root;
  }

  /* the same root in every file of several is a writer's default (FL
   * Studio's packs say 60 throughout where they don't know), not roots */
  if (have_smpl && (count == 1 || distinct)) {
    for (int i = 0; i < count; i++) {
      entry[i].root = entry[i].s->root;
    }

    return 's';
  }

  int *yin = malloc((size_t)count * sizeof(int));
  int *diff = malloc((size_t)count * sizeof(int));
  ENTRY **ord = malloc((size_t)count * sizeof(*ord));

  if (!yin || !diff || !ord) {
    free(yin);
    free(diff);
    free(ord);

    for (int i = 0; i < count; i++) {
      entry[i].root = 60;
    }

    return 'n';
  }

  int ny = 0;
  for (int i = 0; i < count; i++) {
    yin[i] = yin_root(entry[i].s);
    ny += yin[i] >= 0;
  }

  const int from = ny * 2 >= count ? 'y' : 'n';
  if (have_note) {
    /* the named notes: their pitch class certain, the octave's
     * convention the one YIN agrees with */
    int device_count = 0;
    for (int i = 0; i < count; i++) {
      if (yin[i] >= 0) {
        diff[device_count++] = yin[i] - entry[i].name.note;
      }
    }

    int off = device_count ? median(diff, device_count) : 0;
    off = (off >= 0 ? off + 6 : off - 6) / 12 * 12;

    for (int i = 0; i < count; i++) {
      int root = entry[i].name.note + off;
      entry[i].root = root < 0 ? 0 : (root > 127 ? 127 : root);
    }
  }

  else if (have_index) {
    /* the numbers are the order: an octave slip of YIN's (a piano's
     * inharmonic bass) put back above the note before; a file it can't
     * read placed between its neighbours */
    for (int i = 0; i < count; i++) {
      ord[i] = &entry[i];
      ord[i]->root = yin[i];
    }

    qsort(ord, (size_t)count, sizeof(*ord), by_index);
    /* the step from one file to the next: the median of YIN's (its
     * octave slips are outliers to it), then each read put in the
     * octave nearest where that step says it should be */
    int device_count = 0;
    int last = -1;

    for (int i = 0; i < count; i++) {
      if (ord[i]->root >= 0) {
        if (last >= 0) {
          diff[device_count++] = (ord[i]->root - ord[last]->root) / (i - last);
        }

        last = i;
      }
    }

    const int step = device_count ? median(diff, device_count) : 1;
    int prev = -1;

    for (int i = 0; i < count; i++) {
      int root = ord[i]->root;
      if (root < 0) {
        continue;
      }

      if (prev >= 0) {
        const int want = ord[prev]->root + step * (i - prev);
        int best = root;

        for (int shift = -24; shift <= 24; shift += 12) {
          int c = root + shift;
          if (c >= 0 && c <= 127 && abs(c - want) < abs(best - want)) {
            best = c;
          }
        }

        root = best;
      }

      ord[i]->root = root;
      prev = i;
    }

    for (int i = 0; i < count; i++) {
      if (ord[i]->root >= 0) {
        continue;
      }

      int lo = i - 1;
      int hi = i + 1;

      while (lo >= 0 && ord[lo]->root < 0) {
        lo--;
      }

      while (hi < count && ord[hi]->root < 0) {
        hi++;
      }

      int root;
      if (lo >= 0 && hi < count) {
        root = ord[lo]->root +
               (ord[hi]->root - ord[lo]->root) * (i - lo) / (hi - lo);
      }

      else if (lo >= 0) {
        root = ord[lo]->root + (i - lo);
      }

      else if (hi < count) {
        root = ord[hi]->root - (hi - i);
      }

      else {
        /* nothing read: 88 from 1 a piano from A0, else from C3 */
        root =
            (count == 88 && ord[0]->name.index == 1 ? 20
                                                    : 60 - ord[0]->name.index) +
            ord[i]->name.index;
      }

      ord[i]->root = root < 0 ? 0 : (root > 127 ? 127 : root);
    }
  }

  else {
    for (int i = 0; i < count; i++) {
      entry[i].root = yin[i] >= 0 ? yin[i] : 60;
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

/* the velocity range of layer `idx` of `count` (1..127 split evenly) */
static void layer_range(int idx, int count, uint8_t *lo, uint8_t *hi) {
  *lo = (uint8_t)(1 + 127 * idx / count);
  *hi = (uint8_t)(127 * (idx + 1) / count);
}

/* regions for the files in set (all of one key, or one pad): layers by
 * their numbers, turns as round robins */
static int add_layers(DAW_KEYMAP *keymap, ENTRY **set, int count, uint8_t lokey,
                      uint8_t hikey, int root, int one_shot) {
  /* the distinct layers, in order */
  int layers[64];
  int nl = 0;

  for (int i = 0; i < count; i++) {
    int layer = set[i]->name.layer;
    int seen = 0;

    for (int j = 0; j < nl; j++) {
      seen |= layers[j] == layer;
    }

    if (!seen && nl < 64) {
      layers[nl++] = layer;
    }
  }

  qsort(layers, (size_t)nl, sizeof(int), cmp_int);
  for (int li = 0; li < nl; li++) {
    ENTRY *turns[64];
    int track_count = 0;

    for (int i = 0; i < count && track_count < 64; i++) {
      if (set[i]->name.layer == layers[li]) {
        turns[track_count++] = set[i];
      }
    }

    for (int layer = 0; layer < track_count; layer++) {
      DAW_REGION *region = daw_keymap_region(keymap, turns[layer]->s);
      if (!region) {
        return 0;
      }

      region->lokey = lokey;
      region->hikey = hikey;
      region->root = (uint8_t)root;
      layer_range(li, nl, &region->lovel, &region->hivel);
      region->seq_length = (uint32_t)(track_count < 255 ? track_count : 255);
      region->seq_position = (uint32_t)(layer + 1);

      if (one_shot) {
        region->loop_mode = DAW_LOOP_ONE_SHOT;
      }

      else if (turns[layer]->s->has_loop) {
        region->loop_mode = DAW_LOOP_CONTINUOUS;
        region->loop_start = turns[layer]->s->loop_start;
        region->loop_end = turns[layer]->s->loop_end;
      }
    }
  }

  return 1;
}

/* within a group, turns in order: by rr, then the name */
static int cmp_turn(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a;
  const ENTRY *y = *(ENTRY *const *)b;

  if (x->name.layer != y->name.layer) {
    return cmp_layer(x, y);
  }

  if (x->name.rr != y->name.rr) {
    return x->name.rr - y->name.rr;
  }

  return strcmp(x->path, y->path);
}

static int cmp_root(const void *a, const void *b) {
  const ENTRY *x = *(ENTRY *const *)a;
  const ENTRY *y = *(ENTRY *const *)b;
  return x->root != y->root ? x->root - y->root : cmp_turn(a, b);
}

static const char *base_of(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

static int instrument(DAW_PROJECT *project, const char *name, ENTRY *entry,
                      int count, DAW_FOLDER *out) {
  out->kind = DAW_FOLDER_INSTRUMENT;
  out->roots_from = find_roots(entry, count);
  ENTRY **ord = malloc((size_t)count * sizeof(*ord));
  DAW_KEYMAP *keymap = ord ? daw_keymap_add(project, name) : NULL;

  if (!keymap) {
    free(ord);
    return 0;
  }

  for (int i = 0; i < count; i++) {
    ord[i] = &entry[i];
  }

  qsort(ord, (size_t)count, sizeof(*ord), cmp_root);
  int ok = 1;

  for (int i = 0; i < count && ok;) {
    int j = i;
    while (j < count && ord[j]->root == ord[i]->root) {
      j++;
    }

    int prev = i > 0 ? ord[i - 1]->root : -1;
    int next = j < count ? ord[j]->root : 128;
    int root = ord[i]->root;
    uint8_t lo = (uint8_t)(prev < 0 ? 0 : (prev + root) / 2 + 1);
    uint8_t hi = (uint8_t)(next > 127 ? 127 : (root + next) / 2);

    ok = add_layers(keymap, ord + i, j - i, lo, hi, root, 0);
    i = j;
  }

  free(ord);
  out->map = keymap;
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
static void numbers_as_layers(ENTRY *entry, int count) {
  for (int i = 0; i < count; i++) {
    int both = 0;
    int numbers = 0;

    for (int j = 0; j < count; j++) {
      if (strcmp(entry[j].name.sound, entry[i].name.sound)) {
        continue;
      }

      both |= entry[j].name.index >= 0 && entry[j].name.layer >= 0;
      numbers += entry[j].name.index >= 0 || entry[j].name.layer >= 0;
    }

    if (!both && numbers >= 3) {
      for (int j = 0; j < count; j++) {
        if (!strcmp(entry[j].name.sound, entry[i].name.sound) &&
            entry[j].name.index >= 0) {
          entry[j].name.layer = entry[j].name.index;
          entry[j].name.index = -1;
        }
      }
    }
  }
}

static int kit(DAW_PROJECT *project, ENTRY *entry, int count, DAW_FOLDER *out) {
  out->kind = DAW_FOLDER_KIT;
  numbers_as_layers(entry, count);
  ENTRY **set = malloc((size_t)count * sizeof(*set));
  int *done = calloc((size_t)count, sizeof(int));
  out->pads = calloc((size_t)count, sizeof(*out->pads));
  int ok = set && done && out->pads;

  for (int i = 0; i < count && ok; i++) {
    if (done[i]) {
      continue;
    }

    int ns = 0;
    for (int j = i; j < count; j++) {
      if (!done[j] && same_pad(&entry[j], &entry[i])) {
        set[ns++] = &entry[j];
        done[j] = 1;
      }
    }

    qsort(set, (size_t)ns, sizeof(*set), cmp_turn);
    char name[160];
    const char *sound =
        entry[i].name.sound[0] ? entry[i].name.sound : base_of(entry[i].path);

    if (entry[i].name.index >= 0) {
      snprintf(name, sizeof name, "%s %d", sound, entry[i].name.index);
    }

    else {
      snprintf(name, sizeof name, "%s", sound);
    }

    DAW_KEYMAP *keymap = daw_keymap_add(project, name);
    ok = keymap && add_layers(keymap, set, ns, 0, 127, 60, 1);

    if (ok) {
      out->pads[out->n_pads].map = keymap;
      out->pads[out->n_pads].note = -1;
      out->n_pads++;
    }
  }

  /* the notes: the kinds by rank (a kick before a half-open hat), the
   * sounds of no kind after them all */
  unsigned char used[128] = {0};
  for (int rank = 0; rank <= 9 && ok; rank++) {
    for (size_t i = 0; i < out->n_pads; i++) {
      int kind = kind_of(out->pads[i].map->name);
      if (kind >= 0 && KINDS[kind].rank == rank && out->pads[i].note < 0) {
        for (int j = 0; j < 6 && KINDS[kind].notes[j]; j++) {
          if (!used[KINDS[kind].notes[j]]) {
            out->pads[i].note = KINDS[kind].notes[j];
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

int daw_folder_load(DAW_PROJECT *project, const char *dir, uint64_t head,
                    DAW_FOLDER *out, char *err, size_t errlen) {
  memset(out, 0, sizeof(*out));
  DAW_OS_DIR *folder = daw_os_opendir(dir);

  if (!folder) {
    snprintf(err, errlen, "%s: can't open it", dir);
    return 0;
  }

  ENTRY *entry = NULL;
  size_t count = 0;
  size_t cap = 0;
  const DAW_OS_DIRENT *other_entry;

  while ((other_entry = daw_os_readdir(folder)) != NULL) {
    if (other_entry->d_name[0] == '.' ||
        !daw_audio_is_audio(other_entry->d_name)) {
      continue;
    }

    if (count == cap) {
      cap = cap ? cap * 2 : 64;
      ENTRY *grown = realloc(entry, cap * sizeof(*entry));

      if (!grown) {
        break;
      }

      entry = grown;
    }

    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, other_entry->d_name);
    entry[count].path = strdup(path);

    if (entry[count].path) {
      daw_folder_name(other_entry->d_name, &entry[count].name);
      count++;
    }
  }

  daw_os_closedir(folder);
  if (count) {
    /* `entry` is NULL for a folder without audio: qsort wants an array */
    qsort(entry, count, sizeof(*entry), by_path);
  }

  out->files = count;
  /* the samples; those that won't read left out */
  size_t total = 0;
  char why[256];

  for (size_t i = 0; i < count; i++) {
    entry[i].s = daw_sample_load(project, entry[i].path, head, why, sizeof why);
    if (entry[i].s) {
      entry[total++] = entry[i];
    }

    else {
      free(entry[i].path);
    }
  }

  out->missing = count - total;
  int ok = total > 0;

  if (!ok) {
    snprintf(err, errlen, "%s: %s", dir,
             count ? "none of its audio files would read"
                   : "no audio files in it");
  }

  else {
    /* one sound, or all named by notes: an instrument */
    int one = 1;
    int notes = 1;

    for (size_t i = 0; i < total; i++) {
      one &= !strcmp(entry[i].name.sound, entry[0].name.sound);
      notes &= entry[i].name.note >= 0;
    }

    const char *name = base_of(dir);
    ok = one || notes
             ? instrument(project, name[0] ? name : dir, entry, (int)total, out)
             : kit(project, entry, (int)total, out);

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

  for (size_t i = 0; i < total; i++) {
    free(entry[i].path);
  }

  free(entry);
  if (!ok) {
    daw_folder_free(out);
  }

  return ok;
}

void daw_folder_free(DAW_FOLDER *folder) {
  free(folder->pads);
  folder->pads = NULL;
  folder->n_pads = 0;
}

DAW_DEVICE *daw_sampler_add(DAW_CHAIN *chain, const DAW_KEYMAP *keymap) {
  DAW_DEVICE *sampler = daw_chain_add(chain, "daw.sampler");
  if (!sampler) {
    return NULL;
  }

  sampler->data = keymap;
  /* SFZ's times in seconds, the knobs' in ms */
  if (keymap->attack >= 0.0f) {
    daw_device_set(sampler, "attack", keymap->attack * 1000.0f);
  }

  if (keymap->decay >= 0.0f) {
    daw_device_set(sampler, "decay", keymap->decay * 1000.0f);
  }

  if (keymap->sustain >= 0.0f) {
    daw_device_set(sampler, "sustain", keymap->sustain);
  }

  if (keymap->release >= 0.0f) {
    daw_device_set(sampler, "release", keymap->release * 1000.0f);
  }

  return sampler;
}

DAW_DEVICE *daw_folder_add_device(DAW_CHAIN *chain, const DAW_FOLDER *folder) {
  if (folder->kind == DAW_FOLDER_INSTRUMENT) {
    return daw_sampler_add(chain, folder->map);
  }

  DAW_DEVICE *rack = daw_chain_add(chain, DAW_DRUM_RACK);
  for (size_t i = 0; rack && i < folder->n_pads; i++) {
    const DAW_FOLDER_PAD *pad = &folder->pads[i];
    DAW_CHAIN *other_chain =
        daw_rack_add_pad(rack, pad->map->name, (uint8_t)pad->note);

    if (!other_chain || !daw_sampler_add(other_chain, pad->map)) {
      return NULL;
    }

    other_chain->choke =
        pad->note == 42 || pad->note == 44 || pad->note == 46 ? 1 : 0;
  }

  return rack;
}

DAW_KEYMAP *daw_folder_single(DAW_PROJECT *project, const char *path,
                              uint64_t head, int one_shot, char *err,
                              size_t errlen) {
  DAW_SAMPLE *sample = daw_sample_load(
      project, path, head == DAW_SAMPLE_HEAD ? DAW_SAMPLE_ONE_FILE : head, err,
      errlen);
  if (!sample) {
    return NULL;
  }

  DAW_FOLDER_NAME folder_name;
  daw_folder_name(base_of(path), &folder_name);

  DAW_KEYMAP *keymap = daw_keymap_add(
      project, folder_name.sound[0] ? folder_name.sound : base_of(path));
  DAW_REGION *region = keymap ? daw_keymap_region(keymap, sample) : NULL;

  if (!region ||
      !daw_keymap_source(keymap, one_shot ? DAW_KEYMAP_PAD : DAW_KEYMAP_FILE,
                         path)) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  if (one_shot) {
    region->loop_mode = DAW_LOOP_ONE_SHOT;
    return keymap;
  }

  int root = sample->has_root ? sample->root : yin_root(sample);
  region->root = (uint8_t)(root >= 0 ? root : 60);

  if (sample->has_loop) {
    region->loop_mode = DAW_LOOP_CONTINUOUS;
    region->loop_start = sample->loop_start;
    region->loop_end = sample->loop_end;
  }

  return keymap;
}
