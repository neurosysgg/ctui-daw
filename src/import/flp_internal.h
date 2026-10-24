#ifndef DAW_FLP_INTERNAL_H
#define DAW_FLP_INTERNAL_H

/* What the .flp import's files share (flp.c: the events read into a
 * document; flp_build.c: the document into a project; flp_file.c: the
 * files behind the hooks). Only they include it. */

#include "flp.h"

#include <stddef.h>
#include <stdint.h>

/* a playlist item at or past this is pattern (item - base), below it a
 * channel's clip (audio, automation) */
#define FLP_PATTERN_BASE 20480
/* channels' types (event 21) */
enum {
  FLP_SAMPLER = 0,
  FLP_PLUGIN = 2,
  FLP_LAYER = 3,
  FLP_AUDIO = 4,
  FLP_AUTOMATION = 5,
};
/* a note's flags: a slide (it bends the note sounding, starts none) */
#define FLP_NOTE_SLIDE 0x0008
/* a playlist item's flags: muted */
#define FLP_ITEM_MUTED 0x1000
/* a channel's sample flags (143): loops */
#define FLP_SAMPLE_LOOP 0x0008
/* a channel's effect flags (70): reversed */
#define FLP_FX_REVERSE 0x0002
/* a document past these is refused (who_are_u_idea_2: 15000 notes) */
#define FLP_MAX_NOTES (16u << 20)
#define FLP_MAX_ITEMS (4u << 20)
#define FLP_MAX_CHANNELS 4096

typedef struct {
  uint32_t pos, len; /* the file's ticks, from the pattern's start */
  uint16_t chan;     /* the channel's number (event 64's) */
  uint16_t flags;
  uint16_t key;         /* MIDI's */
  uint8_t fine;         /* 120: none */
  uint8_t rel;          /* 64: none */
  uint8_t pan;          /* 64: centre */
  uint8_t vel;          /* 0..128 */
  uint8_t mod_x, mod_y; /* 128: none */
} FLP_NOTE;

typedef struct {
  int num;
  char *name;
  FLP_NOTE *notes;
  size_t n_notes, cap_notes;
} FLP_PATTERN;

typedef struct {
  int num;                      /* event 64's */
  int type;                     /* FLP_SAMPLER, ... (-1 not said) */
  char *name, *sample, *plugin; /* 203, 196, 201 (NULL none) */
  const uint8_t *state;         /* 213, in the file's bytes */
  size_t state_len;
  int enabled;
  int root; /* the key a sample plays unpitched (60) */
  uint32_t sample_flags, fx_flags;
  int n_env;   /* envelopes seen (218: panning, volume, ...) */
  int vol_env; /* the volume envelope's on */
  /* its stretching (215; FL 25 on, ctui-wm's notes/flp.md): the whole
   * sample spans time 192nds of a beat, times 2^(mult / 10000); pitch in
   * cents, mode FL's (-2, 5, ...); time_float 0: an older file's integer
   * (its unit unknown) */
  int stretched;
  float time;
  int32_t pitch, mult, mode;
  int time_float;
  int *layer; /* a layer's channels (94), by number */
  size_t n_layer, cap_layer;
} FLP_CHANNEL;

typedef struct {
  uint32_t pos, len; /* the file's ticks */
  uint32_t track;    /* FL's (500 - the playlist's row) */
  uint16_t item, flags;
  uint32_t start, end;     /* the offsets' bits (ticks, or an f32's: ms) */
  int more;                /* fades and volume read (60 bytes and up) */
  float fade_in, fade_out; /* ms */
  float volume;            /* linear */
} FLP_ITEM;

typedef struct {
  uint32_t pos;
  int type; /* 8: a signature change */
  char *name;
  int num, den;
} FLP_MARKER;

typedef struct {
  char *text;
  unsigned n;
} FLP_LINE;

typedef struct {
  int ppq;
  int major; /* FL's version (0 unknown) */
  char *version;
  double tempo; /* 0: none said */
  int tempo_coarse, tempo_fine;
  int num, den;
  FLP_CHANNEL *ch;
  size_t n_ch, cap_ch;
  FLP_PATTERN *pat;
  size_t n_pat, cap_pat;
  FLP_ITEM *items; /* the first arrangement's */
  size_t n_items, cap_items;
  FLP_MARKER *markers; /* its markers */
  size_t n_markers, cap_markers;
  size_t n_notes;
  int arrangement;    /* the one being read: -1 none, 0 the first */
  size_t other_items; /* on the other arrangements */
  int n_arrangements;
  int mixer; /* past the first mixer insert: channels' events end */
  FLP_LINE *lines;
  size_t n_lines, cap_lines;
  int failed; /* out of memory */
} FLP_DOC;

/* flp.c: the file read into doc; 0 with the reason in err (doc freed by
 * the caller either way) */
int daw_flp_read(FLP_DOC *doc, const uint8_t *b, size_t n, char *err,
                 size_t errlen);
void daw_flp_doc_free(FLP_DOC *doc);
int daw_flp_grow(void *arr, size_t *cap, size_t n, size_t elem);
__attribute__((format(printf, 2, 3))) void daw_flp_report(FLP_DOC *doc,
                                                          const char *fmt, ...);
/* the channel numbered num, NULL none */
FLP_CHANNEL *daw_flp_channel(const FLP_DOC *doc, int num);
/* a COM-ordered (Windows') 16-byte class id as VST3's 32 hex digits */
void daw_flp_cid(const uint8_t *guid, char out[33]);

/* flp_build.c: doc into a new project at rate (NULL out of memory) */
DAW_PROJECT *daw_flp_build(FLP_DOC *doc, uint32_t rate,
                           const DAW_FLP_FILES *files);

#endif
