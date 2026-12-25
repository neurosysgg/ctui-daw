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

const char *daw_pick_cat_name(DAW_PICK_CAT category) {
  return category < DAW_PICK_CATS ? CAT_NAMES[category] : "";
}

const char *daw_pick_cat_menu(DAW_PICK_CAT category) {
  return category < DAW_PICK_CATS ? CAT_MENU[category] : "";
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

DAW_PICK_CAT daw_pick_cat_of(const DAW_DEVICE_TYPE *type) {
  for (size_t i = 0; i < sizeof BUILT_IN / sizeof *BUILT_IN; i++) {
    if (!strcmp(type->id, BUILT_IN[i].id)) {
      return BUILT_IN[i].cat;
    }
  }

  return type->role == DAW_ROLE_MIDI ? DAW_PICK_MIDI : DAW_PICK_OTHER;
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
    const size_t len = end ? (size_t)(end - w) : strlen(w);

    for (size_t i = 0; i < sizeof SUBS / sizeof *SUBS; i++) {
      if (strlen(SUBS[i].word) == len && !strncmp(w, SUBS[i].word, len)) {
        return SUBS[i].cat;
      }
    }

    w = end ? end + 1 : NULL;
  }

  return DAW_PICK_OTHER;
}

void daw_picker_free(DAW_PICKER *picker) {
  free(picker->e);
  free(picker->rows);
  *picker = (DAW_PICKER){.open = picker->open};
}

void daw_picker_clear(DAW_PICKER *picker) {
  picker->n = 0;
  picker->n_rows = 0;
  picker->search[0] = '\0';
  picker->sel = picker->top = 0;
}

int daw_picker_add(DAW_PICKER *picker, const DAW_DEVICE_TYPE *type,
                   const char *vendor, DAW_PICK_CAT category, int instrument) {
  if (picker->n == picker->cap || !picker->e) {
    const size_t cap = picker->cap ? 2 * picker->cap : 64;
    DAW_PICK_ENTRY *grown = realloc(picker->e, cap * sizeof *grown);

    if (!grown) {
      return 0;
    }

    picker->e = grown;
    picker->cap = cap;
  }

  picker->e[picker->n++] = (DAW_PICK_ENTRY){
      type, vendor && vendor[0] ? vendor : NULL,
      category < DAW_PICK_CATS ? category : DAW_PICK_OTHER, instrument};
  return 1;
}

static int by_place(const void *a, const void *b) {
  const DAW_PICK_ENTRY *x = a;
  const DAW_PICK_ENTRY *y = b;

  if (x->cat != y->cat) {
    return x->cat < y->cat ? -1 : 1;
  }

  if (!x->vendor != !y->vendor) {
    return x->vendor ? 1 : -1; /* ours first */
  }

  const int order = strcasecmp(x->type->name, y->type->name);
  if (order) {
    return order;
  }

  if (x->vendor && y->vendor) {
    const int cmp = strcasecmp(x->vendor, y->vendor);
    if (cmp) {
      return cmp;
    }
  }

  return strcmp(x->type->id, y->type->id); /* the same each time */
}

/* every word of the search (spaces between) in its name or vendor */
static int matches(const DAW_PICK_ENTRY *entry, const char *search) {
  char word[64];
  for (const char *w = search; *w;) {
    while (*w == ' ') {
      w++;
    }

    size_t count = 0;
    while (w[count] && w[count] != ' ' && count + 1 < sizeof word) {
      word[count] = w[count];
      count++;
    }

    if (!count) {
      break;
    }

    word[count] = '\0';
    w += count;
    int in = 0;

    for (const char *h = entry->type->name; *h && !in; h++) {
      in = !strncasecmp(h, word, count);
    }

    for (const char *h = entry->vendor; h && *h && !in; h++) {
      in = !strncasecmp(h, word, count);
    }

    if (!in) {
      return 0;
    }
  }

  return 1;
}

static int row(DAW_PICKER *picker, DAW_PICK_ROW_KIND kind,
               DAW_PICK_CAT category, int entry) {
  if (picker->n_rows == picker->rows_cap || !picker->rows) {
    const size_t cap = picker->rows_cap ? 2 * picker->rows_cap : 64;
    DAW_PICK_ROW *grown = realloc(picker->rows, cap * sizeof *grown);

    if (!grown) {
      return 0;
    }

    picker->rows = grown;
    picker->rows_cap = cap;
  }

  picker->rows[picker->n_rows++] = (DAW_PICK_ROW){kind, category, entry};
  return 1;
}

/* the rows from the entries (sorted), nothing about the cursor */
static int make_rows(DAW_PICKER *picker) {
  picker->n_rows = 0;
  const int searching = picker->search[0] != '\0';

  for (size_t i = 0; i < picker->n;) {
    const DAW_PICK_CAT category = picker->e[i].cat;
    size_t end = i;
    int count = 0;

    while (end < picker->n && picker->e[end].cat == category) {
      count += !searching || matches(&picker->e[end], picker->search);
      end++;
    }

    if (count) {
      if (!row(picker, DAW_PICK_ROW_HEAD, category, count)) {
        return 0;
      }

      if (searching || picker->open & 1u << category) {
        int ours = 0;
        for (size_t k = i; k < end; k++) {
          if (searching && !matches(&picker->e[k], picker->search)) {
            continue;
          }

          if (picker->e[k].vendor && ours &&
              !row(picker, DAW_PICK_ROW_SEP, category, -1)) {
            return 0;
          }

          ours = !picker->e[k].vendor;
          if (!row(picker, DAW_PICK_ROW_ITEM, category, (int)k)) {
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
static void place(DAW_PICKER *picker, int entry, int cat) {
  int head = -1;
  int item = -1;

  for (size_t r = 0; r < picker->n_rows; r++) {
    const DAW_PICK_ROW *row = &picker->rows[r];
    if (row->kind == DAW_PICK_ROW_ITEM && entry >= 0 && row->entry == entry) {
      picker->sel = (int)r;
      return;
    }

    if (row->kind == DAW_PICK_ROW_HEAD && (int)row->cat == cat && head < 0) {
      head = (int)r;
    }

    if (row->kind == DAW_PICK_ROW_ITEM && item < 0) {
      item = (int)r;
    }
  }

  picker->sel = head >= 0 ? head : picker->search[0] && item >= 0 ? item : 0;
}

int daw_picker_done(DAW_PICKER *picker, const DAW_DEVICE_TYPE *type) {
  qsort(picker->e, picker->n, sizeof *picker->e, by_place);
  if (!make_rows(picker)) {
    return 0;
  }

  int entry = -1;
  for (size_t i = 0; type && i < picker->n && entry < 0; i++) {
    entry = picker->e[i].type == type ? (int)i : -1;
  }

  place(picker, entry, -1);
  picker->top = 0;
  return 1;
}

int daw_picker_layout(DAW_PICKER *picker) {
  const DAW_PICK_ROW *was =
      picker->sel >= 0 && (size_t)picker->sel < picker->n_rows
          ? &picker->rows[picker->sel]
          : NULL;
  const int entry = was && was->kind == DAW_PICK_ROW_ITEM ? was->entry : -1;
  const int cat = was ? (int)was->cat : -1;

  if (!make_rows(picker)) {
    return 0;
  }

  place(picker, entry, cat);
  return 1;
}

const DAW_PICK_ENTRY *daw_picker_current(const DAW_PICKER *picker) {
  if (picker->sel < 0 || (size_t)picker->sel >= picker->n_rows ||
      picker->rows[picker->sel].kind != DAW_PICK_ROW_ITEM) {
    return NULL;
  }

  return &picker->e[picker->rows[picker->sel].entry];
}

void daw_picker_move(DAW_PICKER *picker, int dir) {
  const int n_rows = (int)picker->n_rows;
  if (!n_rows) {
    return;
  }

  int sel = picker->sel;
  do {
    sel = (sel + (dir < 0 ? -1 : 1) + n_rows) % n_rows;
  } while (picker->rows[sel].kind == DAW_PICK_ROW_SEP && sel != picker->sel);

  picker->sel = sel;
}

void daw_picker_fold(DAW_PICKER *picker, DAW_PICK_CAT category, int open) {
  if (category >= DAW_PICK_CATS) {
    return;
  }

  const unsigned bit = 1u << category;
  const int now = open < 0 ? !(picker->open & bit) : open;

  picker->open = now ? picker->open | bit : picker->open & ~bit;
  if (make_rows(picker)) {
    place(picker, -1, (int)category);
  }
}

void daw_picker_type(DAW_PICKER *picker, char ch) {
  const size_t len = strlen(picker->search);
  if (len + 1 < sizeof picker->search && isprint((unsigned char)ch) &&
      (len || ch != ' ')) {
    picker->search[len] = ch;
    picker->search[len + 1] = '\0';

    if (make_rows(picker)) {
      place(picker, -1, -1);
    }

    picker->top = 0;
  }
}

int daw_picker_erase(DAW_PICKER *picker) {
  const size_t len = strlen(picker->search);
  if (!len) {
    return 0;
  }

  picker->search[len - 1] = '\0';
  daw_picker_layout(picker);
  return 1;
}

void daw_picker_scroll(DAW_PICKER *picker, int visible) {
  visible = visible > 1 ? visible : 1;
  if (picker->sel < picker->top) {
    picker->top = picker->sel;
  }

  else if (picker->sel >= picker->top + visible) {
    picker->top = picker->sel - visible + 1;
  }

  const int last = (int)picker->n_rows - visible;
  if (picker->top > last) {
    picker->top = last > 0 ? last : 0;
  }
}
