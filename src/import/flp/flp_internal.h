#ifndef DAW_FLP_INTERNAL_H
#define DAW_FLP_INTERNAL_H

/* What the .flp import's files share (flp.c: the events read into a
 * document; flp_build.c: the document into a project; flp_file.c: the
 * files behind the hooks). Only they include it. */

#include "flp.h"

#include "engine/model.h"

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
/* a playlist item's flags: muted (FL 25-26: what Consolidate leaves
 * under its render; 0x1000, read as it once, is something else -- on
 * clips that play) */
#define FLP_ITEM_MUTED 0x2000
/* a channel's sample flags (143): loops */
#define FLP_SAMPLE_LOOP 0x0008
/* a channel's effect flags (70): reversed */
#define FLP_FX_REVERSE 0x0002
/* a document past these is refused (the largest seen: 15000 notes) */
#define FLP_MAX_NOTES (16u << 20)
#define FLP_MAX_ITEMS (4u << 20)
#define FLP_MAX_CHANNELS 4096
/* the playlist's tracks (FL's 500) */
#define FLP_MAX_TRACKS 512
/* the mixer: inserts (FL's 125, the master, "current"; 256 room), a
 * slot each of ten */
#define FLP_MAX_INSERTS 256
#define FLP_SLOTS 10
/* an insert's flags (236's second u32) */
#define FLP_INSERT_POLARITY 0x0001
#define FLP_INSERT_SWAP 0x0002
#define FLP_INSERT_FX_ON 0x0004
#define FLP_INSERT_ENABLED 0x0008
#define FLP_INSERT_SOLO 0x1000
/* a value the file didn't give (an init value's i32: FL's default) */
#define FLP_UNSET INT32_MIN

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

/* a value a pattern recorded (223): at pos (the file's ticks, from its
 * start) the target took value, in the control's own units */
typedef struct {
  uint32_t pos;
  uint32_t target;
  int32_t value;
} FLP_PAUTO;

typedef struct {
  int num;
  char *name;
  FLP_NOTE *notes;
  size_t n_notes, cap_notes;
  FLP_PAUTO *autos;
  size_t n_autos, cap_autos;
} FLP_PATTERN;

/* an automation clip's point (234): its time in beats from the clip's
 * start (the file's are from the point before), its value (0..1 of the
 * control's travel; a tempo's past 1), the segment's to it -- its shape
 * (FLP_SHAPE_*) and tension -1..1 */
typedef struct {
  double beat, value;
  float tension;
  uint16_t type;
} FLP_APOINT;
/* a point's shapes (FL's names; 2 and 10 the common ones after 0) */
enum {
  FLP_SHAPE_SINGLE = 0,
  FLP_SHAPE_DOUBLE = 1,
  FLP_SHAPE_HOLD = 2,
  FLP_SHAPE_STAIRS = 3,
  FLP_SHAPE_SMOOTH = 10,
};

/* what an automation clip moves (227: the clip's channel, the target's
 * id -- notes/flp.md decodes them) */
typedef struct {
  int chan;
  uint32_t target;
} FLP_REMOTE;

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
  /* its stretching (215; FL 25 on, notes/flp.md): the whole
   * sample spans time 192nds of a beat, times 2^(mult / 10000); pitch in
   * cents, mode FL's (-2, 5, ...); time_float 0: an older file's integer
   * (its unit unknown) */
  int stretched;
  float time;
  int32_t pitch, mult, mode;
  int time_float;
  int *layer; /* a layer's channels (94), by number */
  size_t n_layer, cap_layer;
  int insert;          /* the mixer insert it feeds (104, older 22) */
  int32_t volume, pan; /* 219: 0..12800 (FLP_UNSET none), pan 6400 centre */
  uint32_t color;      /* 128's (daw_flp_color's; 0 none) */
  FLP_APOINT *points;  /* an automation clip's (234) */
  size_t n_points;
} FLP_CHANNEL;

/* a plugin in a mixer slot */
typedef struct {
  char *plugin, *name;  /* 201, 203 (NULL none) */
  const uint8_t *state; /* 213, in the file's bytes */
  size_t state_len;
  int used;
  int32_t on, mix; /* 225's (FLP_UNSET: on, 100 %); mix 12800 = 100 % */
} FLP_SLOT;

typedef struct {
  int stored; /* its 236 seen */
  char *name;
  uint32_t color; /* 149's, written for those coloured (0 none) */
  uint32_t flags;
  FLP_SLOT slot[FLP_SLOTS];
  /* 235: routed to each insert; 225: the route's level (FLP_UNSET 100 %,
   * 0 a sidechain only) */
  uint8_t route[FLP_MAX_INSERTS];
  int32_t level[FLP_MAX_INSERTS];
  int32_t volume, pan, separation; /* 225's (FLP_UNSET none) */
  /* its EQ's bands (low shelf, peak, high shelf), 225's: the levels in
   * hundredths of a dB (+-1800), the frequencies and widths of 65536 */
  int32_t eq_level[3], eq_freq[3], eq_width[3];
} FLP_INSERT;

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

/* a muted render's own level (DAW_FLP_LIVE): its clip's gain and fades,
 * to go where its parts' audio meets the render's way -- the inserts on
 * the parts' way, off the render's, routed into it (their chains' ends)
 * -- else on the channels whose MIDI plays in its place */
typedef struct {
  uint32_t pos, len;       /* the clip's, the file's ticks */
  float fade_in, fade_out; /* ms */
  float volume;            /* linear */
  int render_ins;          /* the render's channel's insert */
  int *chans;              /* the channels' indices in doc->ch */
  size_t n_chans;
  int *ins; /* the inserts it goes on (none: the channels) */
  size_t n_ins;
} FLP_LIVE_GAIN;

typedef struct {
  int ppq;
  int major; /* FL's version (0 unknown) */
  char *version;
  /* the project info (model.h's DAW_INFO; 194 title, 207 author, 206
   * genre, 197 URL, 195 the comment or 198's as RTF) */
  char *info[DAW_INFO_FIELDS];
  int rtf_comment; /* the comment 198's: a plain 195 doesn't replace it */
  double tempo;    /* 0: none said */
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
  char *track_name[FLP_MAX_TRACKS]; /* its playlist tracks' (by row; NULL) */
  size_t n_notes;
  int arrangement;    /* the one being read: -1 none, 0 the first */
  size_t other_items; /* on the other arrangements */
  int n_arrangements;
  int mixer;           /* past the first mixer insert: channels' events end */
  FLP_INSERT *ins;     /* FLP_MAX_INSERTS of them (NULL: no mixer) */
  int n_ins;           /* stored */
  char *ins_name;      /* the next insert's (its 204 comes before its 236) */
  uint32_t ins_color;  /* ... and its 149 */
  uint32_t ch_color;   /* the channels' most common colour: FL's default */
  FLP_SLOT pending;    /* a slot's plugin before its index (98) */
  FLP_REMOTE *remotes; /* the automation clips' targets */
  size_t n_remotes, cap_remotes;
  FLP_LINE *lines;
  size_t n_lines, cap_lines;
  FLP_LIVE_GAIN *live_gains; /* daw_flp_live's */
  size_t n_live_gains;
  int failed; /* out of memory */
} FLP_DOC;

/* flp.c: the file read into doc; 0 with the reason in err (doc freed by
 * the caller either way) */
int daw_flp_read(FLP_DOC *doc, const uint8_t *bytes, size_t byte_len, char *err,
                 size_t errlen);
void daw_flp_doc_free(FLP_DOC *doc);
int daw_flp_grow(void *arr, size_t *cap, size_t count, size_t elem);
__attribute__((format(printf, 2, 3))) void daw_flp_report(FLP_DOC *doc,
                                                          const char *fmt, ...);
/* FL's colour (R, G, B in a 128 / 149 event's first bytes) as a
 * DAW_TRACK.color */
uint32_t daw_flp_color(uint32_t value);
/* the channel numbered num, NULL none */
FLP_CHANNEL *daw_flp_channel(const FLP_DOC *doc, int num);
/* a COM-ordered (Windows') 16-byte class id as VST3's 32 hex digits */
void daw_flp_cid(const uint8_t *gzip, char out[33]);
/* UTF-16LE text (a Patcher's names) as UTF-8, as an event's (malloc'd;
 * NULL out of memory) */
char *daw_flp_text16(FLP_DOC *doc, const uint8_t *bytes, size_t len);

/* where an insert went (flp_mixer.c), for its automation (flp_auto.c):
 * its track (a group, a return, or its flattened channel's; NULL none),
 * the insert it sits in, its return's order (-1 not one), its one
 * channel when flattened (-1 not), each slot's device (NULL none) and,
 * a slot whose on switch or mix is automated, the Utilities after it in
 * its rack's wet chain and in its dry one (NULL none) */
typedef struct {
  DAW_TRACK *track;
  int parent, ret, flat;
  DAW_DEVICE *slot[FLP_SLOTS];
  DAW_DEVICE *wet[FLP_SLOTS], *dry[FLP_SLOTS];
} FLP_PLACED;

/* a tempo's change from its automation (flp_auto.c): ramping on to the
 * next one, or a step */
typedef struct {
  int64_t tick;
  double bpm;
  int ramp;
} FLP_TEMPO;

/* a slot's FL plugin made one of ours (flp_fx.c): what the slot holds
 * (a rack, or the device) and what it was */
typedef struct {
  DAW_DEVICE *top;
  int kind;
} FLP_NATIVE;

/* where an FL plugin's parameter went: the device, its parameter, FL's
 * 0..1 as its value */
/* an LFOTool's rack waiting for the notes of a MIDI Out channel on its
 * MIDI port (flp_lfotool.c) */
typedef struct {
  DAW_DEVICE *rack;
  int port;
} FLP_EAR;

typedef struct {
  DAW_DEVICE *dev;
  uint32_t param;
  double (*plain)(double value);
} FLP_FXPARAM;

/* what building a project from a document carries (flp_build.c,
 * flp_devices.c, flp_mixer.c, flp_auto.c, flp_fx.c) */
typedef struct {
  FLP_DOC *doc;
  DAW_PROJECT *p;
  const DAW_FLP_FILES *files;
  DAW_TRACK **track; /* by the channel's index in doc->ch, NULL none */
  /* an audio clip channel's notes' track (a pattern's notes play its
   * sample, as a sampler's), NULL none; the same as track when it has no
   * clips of its own */
  DAW_TRACK **noted;
  DAW_CLIP **open; /* the item being placed: its clip per channel */
  size_t *touched; /* the channels open has a clip for */
  size_t n_touched;
  DAW_SAMPLE **sample; /* an audio clip channel's, read once */
  char *tried;
  DAW_DEVICE **inst;  /* each channel's instrument (its index), NULL none */
  FLP_PLACED *placed; /* each insert's (doc->n_ins; NULL no mixer) */
  FLP_NATIVE *natives;
  size_t n_natives, cap_natives;
  FLP_EAR *ears;
  size_t n_ears, cap_ears;
  int64_t end;
  /* counted, a report line each */
  size_t muted, slides, orphans, fine, pan, mods;
  int muting; /* the playlist item being placed is muted */
  /* the Duck (session 91): the kick its LFOTools key from -- an insert
   * (kick_ins, its track once placed) or a channel (kick_ch) --, the
   * inserts on the kick's own path (it, or routed into it: no Duck, it
   * would key itself), the insert whose slots are being made (-1 a
   * channel's), the Ducks made */
  int kick_ins, kick_ch;
  char *in_kick;
  int cur_ins;
  int patching; /* Patchers being made inside each other (flp_patcher.c) */
  DAW_DEVICE **ducks;
  size_t n_ducks, cap_ducks;
} FLP_BUILD;

/* flp_build.c: doc into a new project at rate (NULL out of memory) */
DAW_PROJECT *daw_flp_build(FLP_DOC *doc, uint32_t rate,
                           const DAW_FLP_FILES *files);
void daw_flp_failed(FLP_BUILD *build);
const char *daw_flp_base(const char *path);

/* flp_devices.c: a channel's instrument; a plugin (an instrument, else
 * an effect) at the end of `chain`, what it's called made from prefix
 * (its state file's) and fallback; a sampler channel's sample */
void daw_flp_plugin(FLP_BUILD *build, DAW_CHAIN *chain, const char *internal,
                    const uint8_t *state, size_t len, const char *display,
                    const char *prefix, int instrument);
void daw_flp_sampler(FLP_BUILD *build, DAW_TRACK *track,
                     const FLP_CHANNEL *channel);

/* flp_patcher.c: FL's Patcher (its state `bytes`, `len` bytes) as a rack of
 * ours at the end of `chain`, its plugins made as a slot's (prefix their
 * state files'): 1 made, 0 not (a graph past chains side by side: left to a
 * placeholder) */
int daw_flp_patcher(FLP_BUILD *build, DAW_CHAIN *chain, const uint8_t *bytes,
                    size_t len, const char *prefix);

/* flp_fx.c: FL's own effect name (its state `bytes`, `len` bytes) as ours at
 * the end of `chain`: 1 made, 0 not one of those (left to a placeholder);
 * FL's automation index of one made as our parameter: 1 mapped, 0 not, -1 top
 * isn't one */
int daw_flp_fx(FLP_BUILD *build, DAW_CHAIN *chain, const char *name,
               const uint8_t *bytes, size_t len);
/* a VST2 by its id (record 51's four bytes; its parameters p, n bytes)
 * as ours at the end of ch: 1 made, 0 not one of those */
/* port: the wrapper's MIDI input port (-1 none) */
int daw_flp_vst2(FLP_BUILD *build, DAW_CHAIN *chain, const char *id,
                 const uint8_t *bytes, size_t len, int port);
/* the song's tempo at its start */
double daw_flp_start_bpm(const FLP_BUILD *build);
/* Xfer's LFOTool as ours (flp_lfotool.c): its rack, NULL kept a
 * placeholder (reported); a retriggered one's port waits in build->ears */
DAW_DEVICE *daw_flp_lfotool(FLP_BUILD *build, DAW_CHAIN *chain,
                            const uint8_t *bytes, size_t len, int port);
/* iZotope's state (Ozone, its Imagers): its magic, then a version, the
 * compressed and the plain length, zlib, JSON with every value {"Type",
 * "Value"} -- the JSON by its magic anywhere in p (flp_imager.c), NULL
 * none; a member's value */
#define DAW_FLP_IZ_MAGIC "\xde\x8a\x68\x00"
typedef struct CTUI_JSON CTUI_JSON;
CTUI_JSON *daw_flp_iz_state(const uint8_t *bytes, size_t len,
                            const char *magic);
const CTUI_JSON *daw_flp_iz_value(const CTUI_JSON *object, const char *key);
/* iZotope's Ozone 11 as ours (flp_ozone.c): a rack of its modules, its
 * EQs EQ Eights, the others placeholders; NULL kept a placeholder whole
 * (reported) */
DAW_DEVICE *daw_flp_ozone(FLP_BUILD *build, DAW_CHAIN *chain,
                          const uint8_t *bytes, size_t len);
/* Xfer's SerumFX as our Serum FX (flp_serumfx.c): NULL kept a placeholder
 * (reported) */
DAW_DEVICE *daw_flp_serumfx(FLP_BUILD *build, DAW_CHAIN *chain,
                            const uint8_t *bytes, size_t len);
/* which iZotope imager */
enum { FLP_IMAGER_2, FLP_IMAGER_1, FLP_IMAGER_11 };
/* iZotope's Ozone Imager 2, Imager 1 or Ozone 11 Imager as ours
 * (flp_imager.c): a Utility, or a band split with a Utility a band; NULL
 * kept a placeholder (reported); `bytes` its VST2's record 53 or its VST3's */
DAW_DEVICE *daw_flp_imager(FLP_BUILD *build, DAW_CHAIN *chain,
                           const uint8_t *bytes, size_t len, int which);
/* FL's Vocodex as ours (flp_vocodex.c): our vocoder (and a limiter for
 * its Soundgoodizer), NULL kept a placeholder (reported) */
DAW_DEVICE *daw_flp_vocodex(FLP_BUILD *build, DAW_CHAIN *chain,
                            const uint8_t *bytes, size_t len);
/* after the tracks: each waiting LFOTool hears the MIDI Out channel on
 * its port */
void daw_flp_ears(FLP_BUILD *build);
/* a device made ours remembered as kind (flp_fx.c's, or FLP_NATIVE_KHS);
 * what top was made as, 0 not one of those */
void daw_flp_native(FLP_BUILD *build, DAW_DEVICE *top, int kind);
int daw_flp_native_kind(const FLP_BUILD *build, const DAW_DEVICE *top);
#define FLP_NATIVE_KHS 100
int daw_flp_fx_param(const FLP_BUILD *build, DAW_DEVICE *top, uint32_t index,
                     FLP_FXPARAM *out);

/* flp_khs.c: a Kilohearts plugin's VST3 component state (`bytes`, `len` bytes)
 * read and reported: 1 made into ours at the end of `chain`, 0 not (left to a
 * placeholder; v2 makes none) */
int daw_flp_khs(FLP_BUILD *build, DAW_CHAIN *chain, const char *name,
                const uint8_t *bytes, size_t len);

/* flp_auto.c: the tempo's automation as changes by tick (malloc'd, `count` of
 * them; NULL none or out of memory -- doc->failed says); the automation
 * clips and patterns' values onto the tracks' lanes, the tracks made */
FLP_TEMPO *daw_flp_tempo_auto(FLP_BUILD *build, size_t *count);
void daw_flp_automation(FLP_BUILD *build);
/* what an automation target moves: a channel's (*chan its number) or an
 * insert's (*ins), -1 not */
void daw_flp_target_owner(uint32_t target, int *chan, int *ins);
/* flp_live.c: the consolidated parts played from their MIDI (the
 * document's mute bits moved: DAW_FLP_LIVE) */
void daw_flp_live(FLP_DOC *doc);
/* the muted renders' gains and fades on the tracks playing their MIDI: a
 * Utility at each one's end, its gain a lane (after the tracks and the
 * automation are made) */
void daw_flp_live_gains(FLP_BUILD *build);
/* whether a placed automation clip moves insert ins's slot's on switch
 * (bit 0) or its mix (bit 1) */
int daw_flp_slot_automated(const FLP_BUILD *build, int ins, int slot);
/* FL's ticks as ours */
int64_t daw_flp_tick(const FLP_BUILD *build, uint64_t ticks);

/* flp_mixer.c: the tracks -- the channels' and the mixer's inserts as
 * groups, returns, flattened channels; their effects, levels, sends and
 * sidechains */
void daw_flp_tracks(FLP_BUILD *build);
/* FL's fader value (12800 0 dB, 16000 the top) as a linear gain; a
 * channel's volume knob (12800 = 100 %) */
double daw_flp_fader(int32_t value);
double daw_flp_channel_gain(int32_t value);

#endif
