#define _POSIX_C_SOURCE 200809L
#include "picker.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *const CAT_NAMES[DAW_PICK_CATS] = {
    [DAW_PICK_INSTRUMENTS] = "Instruments",
    [DAW_PICK_MIDI] = "MIDI effects",
    [DAW_PICK_ANALYZERS] = "Analyzers",
    [DAW_PICK_SPACE] = "Delay & Reverb",
    [DAW_PICK_DISTORTION] = "Distortion",
    [DAW_PICK_DYNAMICS] = "Dynamics",
    [DAW_PICK_EQ] = "EQ & Filter",
    [DAW_PICK_MODULATION] = "Modulation",
    [DAW_PICK_PITCH] = "Pitch & Creative",
    [DAW_PICK_UTILITY] = "Utility & Stereo",
    [DAW_PICK_RACKS] = "Racks",
    [DAW_PICK_OTHER] = "Other",
};

/* the same in a menu: & its key, && a plain & */
static const char *const CAT_MENU[DAW_PICK_CATS] = {
    [DAW_PICK_INSTRUMENTS] = "&Instruments",
    [DAW_PICK_MIDI] = "MIDI e&ffects",
    [DAW_PICK_ANALYZERS] = "&Analyzers",
    [DAW_PICK_SPACE] = "&Delay && Reverb",
    [DAW_PICK_DISTORTION] = "Dis&tortion",
    [DAW_PICK_DYNAMICS] = "D&ynamics",
    [DAW_PICK_EQ] = "&EQ && Filter",
    [DAW_PICK_MODULATION] = "&Modulation",
    [DAW_PICK_PITCH] = "&Pitch && Creative",
    [DAW_PICK_UTILITY] = "&Utility && Stereo",
    [DAW_PICK_RACKS] = "&Racks",
    [DAW_PICK_OTHER] = "&Other",
};

const char *daw_pick_cat_name(DAW_PICK_CAT c) {
  return c < DAW_PICK_CATS ? CAT_NAMES[c] : "";
}

const char *daw_pick_cat_menu(DAW_PICK_CAT c) {
  return c < DAW_PICK_CATS ? CAT_MENU[c] : "";
}

/* ours, by id (docs/devices.md's sections, nearly) */
static const struct {
  const char *id;
  DAW_PICK_CAT cat;
} BUILT_IN[] = {
    {"daw.synth", DAW_PICK_INSTRUMENTS},
    {"daw.fm", DAW_PICK_INSTRUMENTS},
    {"daw.granular", DAW_PICK_INSTRUMENTS},
    {"daw.sampler", DAW_PICK_INSTRUMENTS},
    {"daw.external", DAW_PICK_INSTRUMENTS},
    {"daw.eq8", DAW_PICK_EQ},
    {"daw.eq3", DAW_PICK_EQ},
    {"daw.graphiceq", DAW_PICK_EQ},
    {"udsp.svf", DAW_PICK_EQ},
    {"daw.compressor", DAW_PICK_DYNAMICS},
    {"daw.gate", DAW_PICK_DYNAMICS},
    {"daw.limiter", DAW_PICK_DYNAMICS},
    {"daw.transient", DAW_PICK_DYNAMICS},
    {"daw.dynamics", DAW_PICK_DYNAMICS},
    {"daw.multiband", DAW_PICK_DYNAMICS},
    {"daw.mbdynamics", DAW_PICK_DYNAMICS},
    {"daw.vintagecomp", DAW_PICK_DYNAMICS},
    {"daw.maximizer", DAW_PICK_DYNAMICS},
    {"daw.duck", DAW_PICK_DYNAMICS},
    {"daw.delay", DAW_PICK_SPACE},
    {"udsp.delay", DAW_PICK_SPACE},
    {"daw.reverb", DAW_PICK_SPACE},
    {"daw.convolver", DAW_PICK_SPACE},
    {"daw.chorus", DAW_PICK_MODULATION},
    {"daw.ensemble", DAW_PICK_MODULATION},
    {"daw.phaser", DAW_PICK_MODULATION},
    {"daw.saturator", DAW_PICK_DISTORTION},
    {"udsp.clip", DAW_PICK_DISTORTION},
    {"daw.bitcrush", DAW_PICK_DISTORTION},
    {"daw.shifter", DAW_PICK_PITCH},
    {"daw.pitchshift", DAW_PICK_PITCH},
    {"daw.disperser", DAW_PICK_PITCH},
    {"daw.vocoder", DAW_PICK_PITCH},
    {"daw.reverser", DAW_PICK_PITCH},
    {"daw.multifx", DAW_PICK_PITCH},
    {"daw.utility", DAW_PICK_UTILITY},
    {"daw.imager", DAW_PICK_UTILITY},
    {"daw.receive", DAW_PICK_UTILITY},
    {"utrk.gain", DAW_PICK_UTILITY},
    {"daw.mon.loudness", DAW_PICK_ANALYZERS},
    {"daw.mon.spectrum", DAW_PICK_ANALYZERS},
    {"daw.mon.notes", DAW_PICK_ANALYZERS},
    {"daw.mon.scope", DAW_PICK_ANALYZERS},
    {"daw.mon.stereo", DAW_PICK_ANALYZERS},
    {DAW_INSTRUMENT_RACK, DAW_PICK_RACKS},
    {DAW_DRUM_RACK, DAW_PICK_RACKS},
    {DAW_EFFECT_RACK, DAW_PICK_RACKS},
    {DAW_MIDI_RACK, DAW_PICK_RACKS},
};

DAW_PICK_CAT daw_pick_cat_of(const DAW_DEVICE_TYPE *t) {
  for (size_t i = 0; i < sizeof BUILT_IN / sizeof *BUILT_IN; i++) {
    if (!strcmp(t->id, BUILT_IN[i].id)) {
      return BUILT_IN[i].cat;
    }
  }
  return t->role == DAW_ROLE_MIDI ? DAW_PICK_MIDI : DAW_PICK_OTHER;
}

/* VST3's subcategories (ivstcomponent's PlugType), the first known */
static const struct {
  const char *word;
  DAW_PICK_CAT cat;
} SUBS[] = {
    {"Analyzer", DAW_PICK_ANALYZERS},
    {"EQ", DAW_PICK_EQ},
    {"Filter", DAW_PICK_EQ},
    {"Dynamics", DAW_PICK_DYNAMICS},
    {"Mastering", DAW_PICK_DYNAMICS},
    {"Delay", DAW_PICK_SPACE},
    {"Reverb", DAW_PICK_SPACE},
    {"Modulation", DAW_PICK_MODULATION},
    {"Distortion", DAW_PICK_DISTORTION},
    {"Pitch Shift", DAW_PICK_PITCH},
    {"Restoration", DAW_PICK_UTILITY},
    {"Tools", DAW_PICK_UTILITY},
    {"Spatial", DAW_PICK_UTILITY},
    {"Surround", DAW_PICK_UTILITY},
    {"Up-Downmix", DAW_PICK_UTILITY},
    {"Network", DAW_PICK_UTILITY},
};

DAW_PICK_CAT daw_pick_cat_of_sub(const char *sub, int instrument) {
  if (instrument) {
    return DAW_PICK_INSTRUMENTS;
  }
  for (const char *w = sub; w && *w;) {
    const char *end = strchr(w, '|');
    const size_t n = end ? (size_t)(end - w) : strlen(w);
    for (size_t i = 0; i < sizeof SUBS / sizeof *SUBS; i++) {
      if (strlen(SUBS[i].word) == n && !strncmp(w, SUBS[i].word, n)) {
        return SUBS[i].cat;
      }
    }
    w = end ? end + 1 : NULL;
  }
  return DAW_PICK_OTHER;
}

void daw_picker_free(DAW_PICKER *pk) {
  free(pk->e);
  free(pk->rows);
  *pk = (DAW_PICKER){.open = pk->open};
}

void daw_picker_clear(DAW_PICKER *pk) {
  pk->n = 0;
  pk->n_rows = 0;
  pk->search[0] = '\0';
  pk->sel = pk->top = 0;
}

int daw_picker_add(DAW_PICKER *pk, const DAW_DEVICE_TYPE *t, const char *vendor,
                   DAW_PICK_CAT cat, int instrument) {
  if (pk->n == pk->cap || !pk->e) {
    const size_t cap = pk->cap ? 2 * pk->cap : 64;
    DAW_PICK_ENTRY *e = realloc(pk->e, cap * sizeof *e);
    if (!e) {
      return 0;
    }
    pk->e = e;
    pk->cap = cap;
  }
  pk->e[pk->n++] =
      (DAW_PICK_ENTRY){t, vendor && vendor[0] ? vendor : NULL,
                       cat < DAW_PICK_CATS ? cat : DAW_PICK_OTHER, instrument};
  return 1;
}

static int by_place(const void *a, const void *b) {
  const DAW_PICK_ENTRY *x = a, *y = b;
  if (x->cat != y->cat) {
    return x->cat < y->cat ? -1 : 1;
  }
  if (!x->vendor != !y->vendor) {
    return x->vendor ? 1 : -1; /* ours first */
  }
  const int c = strcasecmp(x->type->name, y->type->name);
  if (c) {
    return c;
  }
  if (x->vendor && y->vendor) {
    const int v = strcasecmp(x->vendor, y->vendor);
    if (v) {
      return v;
    }
  }
  return strcmp(x->type->id, y->type->id); /* the same each time */
}

/* every word of the search (spaces between) in its name or vendor */
static int matches(const DAW_PICK_ENTRY *e, const char *search) {
  char word[64];
  for (const char *w = search; *w;) {
    while (*w == ' ') {
      w++;
    }
    size_t n = 0;
    while (w[n] && w[n] != ' ' && n + 1 < sizeof word) {
      word[n] = w[n];
      n++;
    }
    if (!n) {
      break;
    }
    word[n] = '\0';
    w += n;
    int in = 0;
    for (const char *h = e->type->name; *h && !in; h++) {
      in = !strncasecmp(h, word, n);
    }
    for (const char *h = e->vendor; h && *h && !in; h++) {
      in = !strncasecmp(h, word, n);
    }
    if (!in) {
      return 0;
    }
  }
  return 1;
}

static int row(DAW_PICKER *pk, DAW_PICK_ROW_KIND kind, DAW_PICK_CAT cat,
               int entry) {
  if (pk->n_rows == pk->rows_cap || !pk->rows) {
    const size_t cap = pk->rows_cap ? 2 * pk->rows_cap : 64;
    DAW_PICK_ROW *r = realloc(pk->rows, cap * sizeof *r);
    if (!r) {
      return 0;
    }
    pk->rows = r;
    pk->rows_cap = cap;
  }
  pk->rows[pk->n_rows++] = (DAW_PICK_ROW){kind, cat, entry};
  return 1;
}

/* the rows from the entries (sorted), nothing about the cursor */
static int make_rows(DAW_PICKER *pk) {
  pk->n_rows = 0;
  const int searching = pk->search[0] != '\0';
  for (size_t i = 0; i < pk->n;) {
    const DAW_PICK_CAT c = pk->e[i].cat;
    size_t end = i;
    int count = 0;
    while (end < pk->n && pk->e[end].cat == c) {
      count += !searching || matches(&pk->e[end], pk->search);
      end++;
    }
    if (count) {
      if (!row(pk, DAW_PICK_ROW_HEAD, c, count)) {
        return 0;
      }
      if (searching || pk->open & 1u << c) {
        int ours = 0;
        for (size_t k = i; k < end; k++) {
          if (searching && !matches(&pk->e[k], pk->search)) {
            continue;
          }
          if (pk->e[k].vendor && ours && !row(pk, DAW_PICK_ROW_SEP, c, -1)) {
            return 0;
          }
          ours = !pk->e[k].vendor;
          if (!row(pk, DAW_PICK_ROW_ITEM, c, (int)k)) {
            return 0;
          }
        }
      }
    }
    i = end;
  }
  return 1;
}

/* the cursor on entry's row, else on cat's heading (-1: neither), else
 * on the first item (searching) or row */
static void place(DAW_PICKER *pk, int entry, int cat) {
  int head = -1, item = -1;
  for (size_t r = 0; r < pk->n_rows; r++) {
    const DAW_PICK_ROW *w = &pk->rows[r];
    if (w->kind == DAW_PICK_ROW_ITEM && entry >= 0 && w->entry == entry) {
      pk->sel = (int)r;
      return;
    }
    if (w->kind == DAW_PICK_ROW_HEAD && (int)w->cat == cat && head < 0) {
      head = (int)r;
    }
    if (w->kind == DAW_PICK_ROW_ITEM && item < 0) {
      item = (int)r;
    }
  }
  pk->sel = head >= 0 ? head : pk->search[0] && item >= 0 ? item : 0;
}

int daw_picker_done(DAW_PICKER *pk, const DAW_DEVICE_TYPE *t) {
  qsort(pk->e, pk->n, sizeof *pk->e, by_place);
  if (!make_rows(pk)) {
    return 0;
  }
  int entry = -1;
  for (size_t i = 0; t && i < pk->n && entry < 0; i++) {
    entry = pk->e[i].type == t ? (int)i : -1;
  }
  place(pk, entry, -1);
  pk->top = 0;
  return 1;
}

int daw_picker_layout(DAW_PICKER *pk) {
  const DAW_PICK_ROW *was =
      pk->sel >= 0 && (size_t)pk->sel < pk->n_rows ? &pk->rows[pk->sel] : NULL;
  const int entry = was && was->kind == DAW_PICK_ROW_ITEM ? was->entry : -1;
  const int cat = was ? (int)was->cat : -1;
  if (!make_rows(pk)) {
    return 0;
  }
  place(pk, entry, cat);
  return 1;
}

const DAW_PICK_ENTRY *daw_picker_current(const DAW_PICKER *pk) {
  if (pk->sel < 0 || (size_t)pk->sel >= pk->n_rows ||
      pk->rows[pk->sel].kind != DAW_PICK_ROW_ITEM) {
    return NULL;
  }
  return &pk->e[pk->rows[pk->sel].entry];
}

void daw_picker_move(DAW_PICKER *pk, int dir) {
  const int n = (int)pk->n_rows;
  if (!n) {
    return;
  }
  int r = pk->sel;
  do {
    r = (r + (dir < 0 ? -1 : 1) + n) % n;
  } while (pk->rows[r].kind == DAW_PICK_ROW_SEP && r != pk->sel);
  pk->sel = r;
}

void daw_picker_fold(DAW_PICKER *pk, DAW_PICK_CAT c, int open) {
  if (c >= DAW_PICK_CATS) {
    return;
  }
  const unsigned bit = 1u << c;
  const int now = open < 0 ? !(pk->open & bit) : open;
  pk->open = now ? pk->open | bit : pk->open & ~bit;
  if (make_rows(pk)) {
    place(pk, -1, (int)c);
  }
}

void daw_picker_type(DAW_PICKER *pk, char ch) {
  const size_t n = strlen(pk->search);
  if (n + 1 < sizeof pk->search && isprint((unsigned char)ch) &&
      (n || ch != ' ')) {
    pk->search[n] = ch;
    pk->search[n + 1] = '\0';
    if (make_rows(pk)) {
      place(pk, -1, -1);
    }
    pk->top = 0;
  }
}

int daw_picker_erase(DAW_PICKER *pk) {
  const size_t n = strlen(pk->search);
  if (!n) {
    return 0;
  }
  pk->search[n - 1] = '\0';
  daw_picker_layout(pk);
  return 1;
}

void daw_picker_scroll(DAW_PICKER *pk, int vis) {
  vis = vis > 1 ? vis : 1;
  if (pk->sel < pk->top) {
    pk->top = pk->sel;
  } else if (pk->sel >= pk->top + vis) {
    pk->top = pk->sel - vis + 1;
  }
  const int last = (int)pk->n_rows - vis;
  if (pk->top > last) {
    pk->top = last > 0 ? last : 0;
  }
}
