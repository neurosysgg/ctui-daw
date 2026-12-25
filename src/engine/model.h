#ifndef DAW_MODEL_H
#define DAW_MODEL_H

#include <stddef.h>
#include <stdint.h>

#include "bridge.h"
#include "device.h"
#include "tempo.h"

/* The project as edited: Ableton's model (notes/daw.md,
 * "Groups, racks, macros").
 *
 * - Tracks in arranger order; a track's `parent` is the group track it
 *   sits in (-1: the master), and a group precedes its children. A
 *   group sums its children, then runs its own chain; groups nest.
 * - Every track has a chain: devices in series, an instrument at the
 *   head of a MIDI track's, and a mixer (volume, pan, mute, solo).
 * - A rack is a device holding parallel chains, each with its own mixer
 *   and zones (key, velocity, chain selector); racks nest.
 * - Return tracks (d5b, Ableton's A, B, ...) come after every other
 *   track, at most DAW_SENDS: a mixer's sends feed them, each a chain
 *   and a mixer of its own, summed into the master. A drum rack has
 *   returns of its own the same way, fed by its pads' sends.
 *
 * The UI thread's: it allocates freely and is never read by the render.
 * plan.c compiles it into a DAW_PLAN, which is what renders. Every
 * object belongs to the project and goes with daw_project_free().
 *
 * Tracks and devices carry an id, unique in the process and kept for
 * the object's life, so a new plan finds the old plan's instance of the
 * same device (a delay's tail, a voice still sounding) and a playing
 * note its track across an edit (engine.c). */

typedef struct {
  int64_t start;  /* ticks from the clip's start */
  int64_t length; /* ticks, > 0 */
  uint8_t pitch;
  float velocity; /* 0..1 */
  /* its expressions' key in its clip (DAW_NOTE_EXPR.note; 0 none): the
   * clip's alone, never saved, a copy's a new one */
  uint32_t ex;
} DAW_NOTE;

/* A note's expressions (MPE, the MIDI update's m7 e1; Bitwig's note
 * expressions): curves of its own, each a dimension -- pitch in semitones
 * from the note's (+-DAW_EXPR_PITCH_MAX, 0 at rest), pressure and timbre
 * 0..1 (0 at rest) -- of points as automation's (DAW_AUTO_POINT's shapes
 * and curves), their ticks from the note's start. Before a curve's first
 * point it holds the first's value, after its last the last's; a
 * dimension with no points is at rest. The clip keeps them in one array
 * by note key, dimension and tick (one tick has two at most: a jump),
 * the key its DAW_NOTE.ex (noteex.c). Transposed, the curves stay; moved,
 * they go with the note; a note copied, its curves are copied. The
 * dimensions are device.h's (DAW_EXPR_*). */
typedef struct {
  uint32_t note; /* its note's key */
  uint8_t dim;   /* DAW_EXPR_* */
  uint8_t shape; /* DAW_AUTO_SHAPE */
  float value;
  float curve;
  int64_t tick; /* from its note's start */
} DAW_NOTE_EXPR;

typedef struct DAW_SAMPLE DAW_SAMPLE;

/* A point of a MIDI clip's controller lanes (the MIDI update's m2: Ableton's
 * clip envelopes, Bitwig's note-clip expressions): the lane is its kind
 * (device.h's DAW_EV_CC, DAW_EV_CC14, DAW_EV_RPN, DAW_EV_NRPN, DAW_EV_BEND,
 * DAW_EV_PRESSURE, DAW_EV_PROGRAM) and number (a CC's: 0-127, a 14-bit
 * one's 0-31, an RPN's or NRPN's 0-16383 -- its data entry's value 14
 * bits; 0 for the rest); the point as automation's (automation.h's
 * DAW_AUTO_POINT: the curve and shape of the segment after it), its tick from
 * the clip's start, its value 0..1 -- a bend's 0.5 at rest, a program's n /
 * 127. A program's lane holds each value to the next point whatever its shape.
 * The clip keeps them by lane (kind, then number) and by tick; one tick
 * has two at most (a jump). */
typedef struct {
  uint8_t kind;
  uint16_t number;
  uint8_t shape; /* DAW_AUTO_SHAPE */
  float value;
  float curve;
  int64_t tick;
} DAW_CLIP_CTL;

/* A MIDI clip's SysEx (the MIDI update's m5c): each message whole (F0 ..
 * F7, engine/midi.h's daw_midi_sysex_ok) at its tick from the clip's
 * start, its bytes `len` of the clip's sx_data from `at`. The clip keeps
 * them by tick, the order they were put in at one tick; its sx_data holds
 * theirs alone, in that order (clipsx.c). */
typedef struct {
  int64_t tick;
  uint32_t at, len;
} DAW_CLIP_SYSEX;

/* the warp markers a clip holds at most (its map is on the stack where
 * it's read) */
#define DAW_CLIP_MARKERS_MAX 1024

/* a warp marker (d7b): a beat of a warped clip (ticks from its start)
 * pinned to a frame of its sample */
typedef struct {
  int64_t tick;
  int64_t frame;
} DAW_WARP_MARKER;

/* A clip: notes on a MIDI track, a stretch of a sample on an audio
 * track (d3d). An audio clip plays at its own speed whatever the tempo
 * (Ableton's warp off): the sample's frame `offset` sounds at the
 * clip's start, the frames after it at the project's rate after that,
 * to the clip's end or the sample's -- the sample is at the project's
 * rate (resampled at import). Warped (d7: Ableton's Re-Pitch) it
 * follows the song's tempo instead: its audio's own tempo is bpm_milli,
 * so a beat of the song plays rate * 60000 / bpm_milli frames of the
 * sample, faster or slower and the pitch with it, from `offset` at the
 * clip's start. Its warp markers (d7b), when it has any, pin beats of
 * it to frames of the sample: between two the speed is what joins them,
 * before the first and past the last its BPM's, from that marker (the
 * offset then follows them). Its gain and fades shape it: linear fades
 * in frames, from either edge, each with a curve (daw_clip_fade).
 *
 * Tonal (the sample editor's se3, Ableton's Complex) a warped clip keeps
 * its pitch whatever its speed; transposed (either mode, warped or not)
 * its pitch moves by `transpose` cents, its speed not, its formants kept
 * where they were when `formants` is on. Either is an offline render
 * (engine/tonal.h): the clip as it sounds on the timeline, made off the
 * UI's thread and kept in the project's renders; `render` is the one the
 * clip plays (the UI's sync assigns it before each install; NULL while
 * it's made: the clip plays Re-Pitch meanwhile, untransposed).
 *
 * Its effects (the sampler's Sample section's; live, the file untouched)
 * are `fx`. Reversed it reads its sample mirrored: frame f of everything
 * above -- the offset, the markers, the map -- is frame total - 1 - f of
 * the file, so trims, splits and warping work as they do forwards. */
enum {
  DAW_CLIP_REVERSE = 1u << 0,
  DAW_CLIP_INVERT = 1u << 1,
  DAW_CLIP_SWAP = 1u << 2,      /* its sides swapped */
  DAW_CLIP_MONO = 1u << 3,      /* its sides summed */
  DAW_CLIP_NORMALIZE = 1u << 4, /* to its file's loudest frame */
};

/* a fade's curve (DAW_CLIP.curve_in, curve_out): -1 .. 1, held inside
 * DAW_CLIP_CURVE_MAX. Its gain at x (0 .. 1 of the way in from the
 * silent end) is x / (x + k (1 - x)), k = (1 - curve) / (1 + curve):
 * 0 is x itself (k is 1: the bits of a linear fade), + fuller (rises
 * fast, about equal power at +0.4), - slower (exponential-like); no libm,
 * so the same bits on every libc */
#define DAW_CLIP_CURVE_MAX 0.95f
/* a clip's transpose, cents either way: two octaves */
#define DAW_CLIP_TRANSPOSE_MAX 2400
static inline float daw_clip_fade_k(float curve) {
  const float c = curve < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
                  : curve > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                               : curve;
  return (1.0f - c) / (1.0f + c);
}
static inline float daw_clip_fade(float x, float factor) {
  return factor == 1.0f ? x : x / (x + factor * (1.0f - x));
}

typedef struct {
  int64_t start;  /* ticks on the timeline */
  int64_t length; /* ticks; notes past it are cut there */
  DAW_NOTE *notes;
  size_t n_notes, cap_notes;
  /* a MIDI clip's controller lanes' points (above), by lane and tick */
  DAW_CLIP_CTL *ctls;
  size_t n_ctls, cap_ctls;
  /* its notes' expressions (above), by note key, dimension and tick */
  DAW_NOTE_EXPR *ex;
  size_t n_ex, cap_ex;
  /* its SysEx (above), by tick, and their bytes */
  DAW_CLIP_SYSEX *sysex;
  size_t n_sysex, cap_sysex;
  uint8_t *sx_data;
  size_t n_sx_data, cap_sx_data;
  /* an audio clip's (NULL sample: a MIDI clip) */
  const DAW_SAMPLE *sample;
  int64_t offset;            /* the sample's frame at the clip's start */
  float gain;                /* dB */
  int64_t fade_in, fade_out; /* frames */
  float curve_in, curve_out; /* -1 .. 1, 0 linear (daw_clip_fade) */
  int warp;                  /* follows the song's tempo (d7) */
  uint32_t bpm_milli;        /* its audio's tempo, thousandths of a BPM */
  DAW_WARP_MARKER *markers;  /* by tick and by frame, both rising */
  size_t n_markers, cap_markers;
  uint32_t fx;       /* DAW_CLIP_* */
  int tonal;         /* warped, its pitch kept (else Re-Pitch) */
  int32_t transpose; /* cents, +-DAW_CLIP_TRANSPOSE_MAX */
  int formants;      /* transposed, its formants kept */
  /* not saved, not an undo step: the render it plays (above) */
  const DAW_SAMPLE *render;
  /* deactivated (session 91; Ableton's clip activator, FL's muted
   * playlist clip): kept where it is, edited as any, never played */
  int muted;
  /* its own name and colour (DAW_COLOR_SET's), else its track's */
  char name[64];
  uint32_t color;
} DAW_CLIP;

/* the most return tracks (Ableton's A..L), and a drum rack's returns */
#define DAW_SENDS 12

typedef struct {
  float volume; /* linear gain, 1 = 0 dB */
  float pan;    /* -1..1, a balance (udsp_pan_gains' UDSP_PAN_BALANCE) */
  int mute, solo;
  /* sends (d5b): linear gains into the returns by their order -- the
   * project's return tracks (a track's mixer), its rack's returns (a
   * rack chain's); 0 off. A return's own reach only the returns after
   * it. */
  float send[DAW_SENDS];
} DAW_MIXER;

/* a sample's waveform summarised for drawing: level k holds the min and
 * max of each DAW_PEAK_BASE << (DAW_PEAK_STEP * k) frames (both
 * channels together), interleaved min, max */
#define DAW_PEAK_BASE 64
#define DAW_PEAK_STEP 2 /* each level 4 times coarser */
#define DAW_PEAK_LEVELS 8
#define DAW_PEAK_BANDS 3 /* below 250 Hz, up to 4 kHz, above */
typedef struct {
  float *v[DAW_PEAK_LEVELS];
  /* each bin's energy per band (the channels' mean, summed over its
   * frames): what a waveform is coloured by, its RMS */
  float *e[DAW_PEAK_LEVELS];
  uint64_t n[DAW_PEAK_LEVELS]; /* pairs */
} DAW_PEAKS;

/* audio a device plays (a sampler's sample) or a clip, decoded whole or
 * its head, at its own rate; the project's, shared by any number of
 * devices and clips */
struct DAW_SAMPLE {
  char *path;
  float *frames; /* interleaved: all of it, or its head when streamed */
  uint32_t frame_count, rate, channels;
  /* the rest is read from path as it plays (stream.h): frame_count is
   * the head's; the file's end is found when the reader gets there */
  int streamed;
  /* the file's own (WAV's smpl chunk): the note that plays it unpitched,
   * its loop [loop_start, loop_end); has_* 0 when it says nothing */
  int has_root, root, has_loop;
  uint64_t loop_start, loop_end;
  /* the file's frames, 0 not known (a streamed compressed file's end is
   * found when it's read to): an audio clip's sample always knows */
  uint64_t total;
  /* the waveform (a clip's sample: the UI's, made at load), NULL none */
  DAW_PEAKS *peaks;
  /* read with every channel the file has (a convolver's response, d12),
   * not a sampler's first two */
  int all_channels;
  /* the loudest of frames, any channel: what a sampler normalizes by; of
   * the whole file once its waveform is made (a clip's sample) */
  float peak;
  /* a placeholder while the loader reads it (u1: path, rate, channels
   * and total known, no frames): no plan plays it -- it's filled in
   * place on the UI thread, then the song installed again */
  int loading;
  /* a file that wouldn't read at load: `loading` for good (nothing plays
   * it), so what uses it stays in the project, saved naming the file */
  int missing;
};

/* A sampler's map (daw.sampler, the d2e sampler): regions, each a
 * sample answering a range of keys and velocities -- SFZ's model
 * (src/import/sfz/sfz.c reads it, folder.c makes one from a folder's names).
 * The project's, shared by any number of devices. */

typedef enum {
  DAW_LOOP_NONE,       /* to the sample's end, a note off releases */
  DAW_LOOP_ONE_SHOT,   /* to the end whatever the note off (a drum) */
  DAW_LOOP_CONTINUOUS, /* loops from the start to the release's end */
  DAW_LOOP_SUSTAIN,    /* loops while held, then on to the end */
} DAW_LOOP_MODE;

typedef enum {
  DAW_TRIGGER_ATTACK,  /* plays on a note on */
  DAW_TRIGGER_RELEASE, /* on its note off (a piano's key noise) */
} DAW_TRIGGER;

typedef struct {
  const DAW_SAMPLE *sample;
  uint8_t lokey, hikey; /* MIDI notes, inclusive */
  uint8_t lovel, hivel; /* MIDI velocities 1..127, inclusive */
  uint8_t root;         /* the key that plays it unpitched */
  int transpose;        /* semitones */
  float tune;           /* cents */
  float keytrack;       /* cents a key (100: a semitone each) */
  float volume;         /* dB */
  float pan;            /* -1..1 */
  float amp_veltrack;   /* 0..1: how much velocity scales it */
  uint64_t offset;      /* the first frame played */
  uint64_t end;         /* one past the last; 0: the sample's end */
  DAW_LOOP_MODE loop_mode;
  uint64_t loop_start, loop_end; /* frames, [start, end) */
  /* chokes: a region starting in group g stops every voice whose
   * off_by is g (an open hi-hat by a closed one); 0 none */
  uint32_t group, off_by;
  /* round robin: the region plays on the seq_position-th of every
   * seq_length notes it answers (1 of 1: always) */
  uint32_t seq_length, seq_position;
  float lorand, hirand; /* plays when a note's random draw is in [lo, hi) */
  DAW_TRIGGER trigger;
} DAW_REGION;

/* the most regions a keymap holds (a sampler keeps a round-robin
 * counter for each) */
#define DAW_KEYMAP_MAX 8192

/* where a keymap came from, so a preset or a project can load it again */
typedef enum {
  DAW_KEYMAP_MADE,   /* built in code: nothing to load */
  DAW_KEYMAP_SFZ,    /* an SFZ file */
  DAW_KEYMAP_FOLDER, /* a folder's samples across the keys */
  DAW_KEYMAP_FILE,   /* one file across the keys */
  DAW_KEYMAP_PAD,    /* one file, a drum pad's one shot */
  DAW_KEYMAP_KIT,    /* a pad of a folder's kit: the one by its name */
} DAW_KEYMAP_SOURCE;

typedef struct {
  char *name;
  DAW_KEYMAP_SOURCE source;
  char *path; /* the source's; NULL for DAW_KEYMAP_MADE */
  DAW_REGION *regions;
  size_t n_regions, cap_regions;
  /* the envelope the file asks for (SFZ's ampeg_*, seconds and 0..1),
   * a sampler's knobs set from it on load; < 0 where it says nothing */
  float attack, decay, sustain, release;
  /* a placeholder while the loader reads it (u1c): no regions yet, no
   * instance given it -- filled on the UI thread (daw_keymap_take) */
  int loading;
} DAW_KEYMAP;

typedef struct DAW_CHAIN DAW_CHAIN;

/* where a sidechain is taken from a track: after its devices (Ableton's
 * "Post FX": heard or not, so a muted track can still key a compressor),
 * or after its mixer (volume, pan; silent while muted) */
typedef enum {
  DAW_TAP_POST_FX,
  DAW_TAP_POST_MIXER,
} DAW_TAP;

/* an input bus's source: a track by id (0: none -- the bus stays
 * inactive, as when the track's gone) */
typedef struct {
  uint32_t track;
  DAW_TAP tap;
} DAW_ROUTE;

/* A rack's macros (Ableton's): its parameters after the selector, each
 * moving any number of parameters inside the rack (DAW_MACRO_MAP). A
 * mapping sweeps its target between min and max (plain values; min >
 * max inverts) along the target's own travel (daw_param_to_norm: a
 * cutoff logarithmically, as its knob turns), as the macro goes 0..127.
 * A parameter belongs to one macro at most; a rack's macro may itself
 * be the target of an outer rack's. control.h moves them. */
#define DAW_MACROS 8
/* rack parameter index of macro k (0 .. DAW_MACROS - 1) */
#define DAW_RACK_MACRO(macro) (1u + (uint32_t)(macro))

/* An effect rack's split (d10d, Kilohearts' Multipass): what each of its
 * chains takes of the rack's input. Whole: all of it (Ableton's racks);
 * bands: chain k band k of a Linkwitz-Riley crossover (c-µdsp's xover.h,
 * flat in level), as many bands as chains up to DAW_RACK_BANDS, split at
 * the rack's parameters DAW_RACK_SPLIT(0 ..), automatable; mid / side:
 * chain 0 the mid in both channels, chain 1 the side, decoded back as
 * they come out (mid + side left, mid - side right); left / right: chain
 * 0 the left in both channels, chain 1 the right, each giving back its
 * own channel; bands at 12 dB: the bands' split at 12 dB an octave
 * (Linkwitz-Riley's second order: LFOTool's split, notes/vst-replace.md
 * step 2), appended; bands at linear phase: the
 * bands' magnitudes Linkwitz-Riley's at zero phase, ~16 ms late
 * (Kilohearts' Multipass, notes/render-tests.md), appended.
 * The chains past those get nothing. */
typedef enum {
  DAW_RACK_WHOLE,
  DAW_RACK_BANDS,
  DAW_RACK_MID_SIDE,
  DAW_RACK_LEFT_RIGHT,
  DAW_RACK_BANDS_12,
  DAW_RACK_BANDS_LINEAR,
} DAW_RACK_SPLIT_MODE;
/* a split into bands, any of them */
static inline int daw_rack_banded(int split) {
  return split == DAW_RACK_BANDS || split == DAW_RACK_BANDS_12 ||
         split == DAW_RACK_BANDS_LINEAR;
}
#define DAW_RACK_BANDS_MAX 5
/* an effect rack's parameter index of split point k (0 .. MAX - 2) */
#define DAW_RACK_SPLIT(split) (DAW_RACK_MACRO(DAW_MACROS) + (uint32_t)(split))
#define DAW_RACK_PARAMS DAW_RACK_SPLIT(DAW_RACK_BANDS_MAX - 1)
static inline int daw_rack_split_param(uint32_t param) {
  return param >= DAW_RACK_SPLIT(0) && param < DAW_RACK_PARAMS;
}

/* A rack's modulators (d13, Kilohearts' Multipass): DAW_RACK_MODS of
 * them, each a set of the rack's parameters after the split points (the
 * other racks hold those points too, hidden, so every rack's indices are
 * the same). One value each for the whole rack (monophonic), worked out
 * every DAW_MOD_CR frames (engine/modulator.h), moving what its routes
 * reach (DAW_MOD_ROUTE): a parameter inside the rack, or the rack's own
 * -- a macro, the selector, a split point, another modulator's. Off is
 * a slot not in use. */
#define DAW_RACK_MODS 8
typedef enum {
  DAW_MOD_KIND,     /* DAW_MOD_KINDS: off, LFO, random, envelope */
  DAW_MOD_SHAPE,    /* an LFO's (DAW_MOD_SHAPES) */
  DAW_MOD_RATE,     /* Hz, unsynced */
  DAW_MOD_SYNC,     /* to the tempo: a division's cycle */
  DAW_MOD_DIV,      /* the division (DAW_MOD_DIVS) */
  DAW_MOD_PHASE,    /* degrees added to an LFO's */
  DAW_MOD_SMOOTH,   /* random: % of a step gliding to the next value */
  DAW_MOD_UNIPOLAR, /* 0..1 out, not -1..1 */
  /* an envelope's (d13b): ms, ms, %, ms -- 0..1 out, started by every
   * note on the rack hears, released once none is held; each segment
   * bent by its slope (-1..1, 0 a line; towards 1 late, towards -1
   * early: FM's), after it (the panel's columns: a stage over its slope;
   * the ids say what's saved, not this order) */
  DAW_MOD_ATTACK,
  DAW_MOD_A_SLOPE,
  DAW_MOD_DECAY,
  DAW_MOD_D_SLOPE,
  DAW_MOD_SUSTAIN,
  DAW_MOD_RELEASE,
  DAW_MOD_R_SLOPE,
  /* an LFO's or a random one's (DAW_MOD_RETRIGS): back to its phase at a
   * note on -- once (LFOTool's Env, notes/vst-replace.md v6):
   * then a cycle and held at its end until the next */
  DAW_MOD_RETRIG,
  /* an LFO's drawn shape (its shape DAW_MOD_DRAWN): a count, then
   * DAW_MOD_MAX_POINTS points of x (0..1 of a cycle), y (-1..1) and the
   * curve to the next, sorted by x -- the synth's LFOs' (synth.h's
   * daw_synth_points_at plays them); the editor's, not knobs */
  DAW_MOD_POINTS,
  DAW_MOD_FIELDS = DAW_MOD_POINTS + 1 + 3 * 32,
} DAW_MOD_FIELD;
#define DAW_MOD_MAX_POINTS 32
enum { DAW_MOD_OFF, DAW_MOD_LFO, DAW_MOD_RANDOM, DAW_MOD_ENV, DAW_MOD_KINDS_N };
enum { DAW_RETRIG_OFF, DAW_RETRIG_ON, DAW_RETRIG_ONCE, DAW_MOD_RETRIGS_N };
/* rack parameter index of modulator k's field f */
#define DAW_RACK_MOD(mod, field)                                               \
  (DAW_RACK_PARAMS + (uint32_t)(mod) * DAW_MOD_FIELDS + (uint32_t)(field))
/* every rack's parameters */
#define DAW_RACK_ALL DAW_RACK_MOD(DAW_RACK_MODS, 0)
/* an effect rack's own dry / wet (% of its chains' sum, the rest what
 * came in) and output gain (dB) after them (Kilohearts' containers have
 * both: notes/vst-replace.md v4b); the other racks haven't
 * them. Automatable, a macro's or a modulator's to move as the split
 * points are. */
#define DAW_RACK_MIX DAW_RACK_ALL
#define DAW_RACK_GAIN (DAW_RACK_ALL + 1)
#define DAW_RACK_ALL_FX (DAW_RACK_ALL + 2)
/* the modulator whose field param is, -1 none */
static inline int daw_rack_mod_of(uint32_t param) {
  return param >= DAW_RACK_PARAMS && param < DAW_RACK_ALL
             ? (int)((param - DAW_RACK_PARAMS) / DAW_MOD_FIELDS)
             : -1;
}

/* a rack's own parameters its own macros and modulators may move: the
 * selector, the split points, the modulators' */
static inline int daw_rack_own(uint32_t param) {
  return param == DAW_RACK_SELECTOR || param >= DAW_RACK_SPLIT(0);
}

/* a rack's own parameters its modulators may move: those and its macros
 * (a modulator never loops back through them) */
static inline int daw_rack_own_mod(uint32_t param) {
  return param < DAW_RACK_ALL_FX;
}

/* a modulator's route (d13): its value, times depth, added to the
 * target's travel (daw_param_to_norm, 0..1, clamped there) on top of
 * where the knob, its lane or its macro put it. One route per modulator
 * and target; a target may have several, from any modulator of its
 * racks (theirs summed). */
typedef struct {
  uint32_t mod;    /* 0 .. DAW_RACK_MODS - 1 */
  uint32_t device; /* the target's id: inside the rack, or the rack */
  uint32_t param;  /* its index into its type's params (by_id: its id) */
  float depth;     /* -1..1 of the target's travel */
  uint8_t by_id;   /* a placeholder's, read from a file (DAW_ENVELOPE's) */
} DAW_MOD_ROUTE;

typedef struct {
  uint32_t macro;  /* 0 .. DAW_MACROS - 1 */
  uint32_t device; /* the target's id, somewhere inside the rack */
  uint32_t param;  /* its index into its type's params (by_id: its id) */
  float min, max;  /* plain */
  uint8_t by_id;   /* a placeholder's, read from a file (DAW_ENVELOPE's) */
} DAW_MACRO_MAP;

/* where an audio track's input comes from (d4a; an External Instrument's
 * audio, m4c): a source by the
 * driver's name for it (io/driver.h's DAW_DRIVER_SOURCE; NULL: none),
 * its first channel (0-based) and how many (1 mono, 2 a stereo pair) */
typedef struct {
  char *source;
  uint32_t channel, channels;
} DAW_INPUT;

typedef struct {
  uint32_t id;
  const DAW_DEVICE_TYPE *type;
  float *params; /* type->n_params */
  /* what the device plays, the project's (init()'s data): a sample for
   * utrk.voice, a keymap for daw.sampler; NULL none */
  const void *data;
  int bypass;
  /* each input bus's source, by the type's bus index (the main input's
   * is io: its entry unused) */
  DAW_ROUTE input[DAW_MAX_BUSES];
  DAW_CHAIN **chains; /* a rack's */
  size_t n_chains;
  /* a drum rack's returns (d5b), fed by its chains' sends */
  DAW_CHAIN **returns;
  size_t n_returns;
  DAW_MACRO_MAP *maps; /* a rack's macros' mappings */
  size_t n_maps, cap_maps;
  /* a macro's name ("": "Macro k"), and those that set notes: stepped
   * in semitones, shown as the note their first target's on */
  char macro_name[DAW_MACROS][16];
  uint8_t macro_notes;
  DAW_MOD_ROUTE *routes; /* a rack's modulators' routes (d13) */
  size_t n_routes, cap_routes;
  /* a plugin's knobs (Ableton's Configure, d6c2): the parameters picked
   * for its panel, in the order picked; while configured is 0, the
   * default (src/ui/layout.c: all of them for a small plugin) */
  uint32_t *shown;
  size_t n_shown;
  int configured;
  /* the panel folded to its title (Ableton's), and its type's groups
   * folded to their names (a bit each, 1u << group); the view's: saved,
   * not an undo step */
  int folded;
  uint32_t folded_groups;
  /* the band whose knobs its band display shows (DAW_PICTURE.band_group),
   * the low one 0; the view's: saved, not an undo step */
  int band;
  /* a rack's chain list (a drum rack's pads) and its own knobs on its
   * panel: 0 as src/ui/layout.c's daw_ui_rack_list / daw_ui_rack_knobs
   * say, 1 shown, -1 hidden; the view's: saved, not an undo step */
  int show_list, show_knobs;
  /* an effect rack's split (DAW_RACK_SPLIT_MODE; an undo step, saved) */
  int split;
  /* an effect rack's dry (its dry / wet's) through a crossover the same as
   * the first band split in its first chain, the bands summed: Kilohearts'
   * Multipass, whose dry is its split's sum (measured:
   * notes/render-tests.md) -- 0 the input as it came (saved) */
  int dry_bands;
  /* the notes a rack's modulators hear (d13b, an envelope's, a note's
   * retrigger): an instrument or MIDI rack's own, an effect rack's its
   * track's -- or this track's (by id: a MIDI sidechain; 0 none, gone:
   * its own) */
  uint32_t notes_from;
  /* a type that sends_midi's port (m4a): the driver's name for a
   * hardware MIDI input (io/driver.h's DAW_DRIVER_PORT; NULL none),
   * saved, not an undo step (an audio track's input's way) -- and the
   * driver's output slot it goes out on, 1 + the slot (0 none): the UI's,
   * from the patch it made (ui/inputs.h's daw_ui_midi_patch), not saved */
  char *port;
  uint32_t out_slot;
  /* a type that takes_audio's source (m4c): an input as an audio track's
   * (saved, not an undo step, as the port), and the UI's -- the driver's
   * input slots it reads, 1 + each (0 none; ui/inputs.h's daw_ui_patch),
   * and that input's latency (frames, the driver's), not saved */
  DAW_INPUT audio_in;
  uint32_t in_slot[2];
  uint32_t in_latency;
} DAW_DEVICE;

struct DAW_CHAIN {
  char *name;
  DAW_DEVICE **devices;
  size_t n_devices;
  DAW_MIXER mixer;
  /* zones (a rack's chains): the notes it takes, and the selector range
   * it answers; everything by default */
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  float sel_lo, sel_hi;
  /* the note its devices get for any it takes (a drum pad's play note),
   * -1 the one it took; and its choke group among its rack's chains (a
   * note on in one stops the others' voices), 0 none */
  int play_note;
  uint32_t choke;
  /* a return's (a return track's chain, a rack's return): the sends into
   * it taken before the senders' faders (Ableton's Pre), else after */
  int pre;
};

typedef enum {
  DAW_TRACK_MIDI,
  DAW_TRACK_GROUP,
  DAW_TRACK_AUDIO, /* audio clips, effects, no instrument (Ableton's) */
  /* fed by the sends, effects, no clips; after every other track */
  DAW_TRACK_RETURN,
} DAW_TRACK_KIND;

/* a MIDI track's MPE zone (DAW_TRACK.midi_mpe): the lower's master
 * channel 1, its notes on 2-16; the upper's master 16, its notes on 15-1 */
enum { DAW_MPE_OFF, DAW_MPE_LOWER, DAW_MPE_UPPER };
#define DAW_MPE_BEND 48 /* MPE's notes' bend range, semitones */

/* a MIDI track's input that isn't a port (DAW_TRACK.midi_in) */
#define DAW_MIDI_IN_KEYS "@keys"
#define DAW_MIDI_IN_OFF "@none"

/* what an armed track hears of its input while it plays (Ableton's): In
 * always (its clips silent), Auto while armed -- unless it's playing
 * back, not recording --, Off never (the interface monitors) */
typedef enum {
  DAW_MONITOR_AUTO,
  DAW_MONITOR_IN,
  DAW_MONITOR_OFF,
} DAW_MONITOR;

/* a lane of automation (automation.h, d5c) */
typedef struct DAW_ENVELOPE DAW_ENVELOPE;

typedef struct DAW_TRACK {
  uint32_t id;
  char *name;
  DAW_TRACK_KIND kind;
  int parent; /* a group track's index, -1 for the master */
  /* a return's output (Bitwig's group FX tracks): summed into the group
   * track with this id, at the end of its tracks; 0 (or the group gone)
   * the master. Only that group's tracks reach it (daw_send_reaches).
   * The return stays among the returns, in the master. */
  uint32_t into;
  /* its rows in the Arrangement at the default zoom (zoomed with the
   * others), 0 the view's (the view's, saved; not an undo step) */
  int lane_rows;
  /* a group's tracks folded away in the Arrangement (the view's, saved
   * with the project; not an undo step) */
  int folded;
  /* its colour (FL's, Ableton's: its header, its clips, its strip),
   * 0xRRGGBB with DAW_COLOR_SET; 0 none -- its group's shows, else the
   * screen's by its place (an undo step, saved) */
  uint32_t color;
  DAW_CHAIN chain;
  DAW_CLIP **clips;
  size_t n_clips;
  /* an audio track's input, armed (to record; saved, not an undo step)
   * and monitored */
  DAW_INPUT input;
  int arm;
  DAW_MONITOR monitor;
  /* the driver's input slots its channels come in on (-1 none): the
   * UI's, from the patch it made (ui/inputs.h), not saved */
  int slot[2];
  /* a MIDI track's input (m3): a port by the driver's alias (io/driver.h's
   * DAW_DRIVER_PORT name; NULL every port and the computer keyboard,
   * DAW_MIDI_IN_KEYS the keyboard alone, DAW_MIDI_IN_OFF none) and a
   * channel (0 every one, else 1-16); saved, an undo step (an audio
   * track's input's way). Its monitor above: Auto hears it armed (or
   * selected, no MIDI track armed), In always, Off never (recorded
   * still); its clips play whatever it hears. */
  char *midi_in;
  uint8_t midi_channel;
  /* m7 e5a: an MPE zone (DAW_MPE_*: the channel above not looked at) --
   * a note's own channel's bend, pressure and CC 74 its expressions, the
   * master channel's the track's -- and the notes' bend range in
   * semitones (0: MPE's 48); saved, an undo step */
  uint8_t midi_mpe, mpe_bend;
  /* the driver's MIDI input slot its port comes in on (1-based, 0
   * none): the UI's, from daw_ui_midi_in_patch, not saved */
  uint8_t midi_slot;
  /* take lanes (d4d, Ableton 12's): the takes recorded on it, each a
   * lane of clips that never play -- a track of its kind, held here and
   * not in the project's list (no chain used, never in a plan) --
   * comped into its own clips (ui/arrange/arrange.h's daw_arr_comp); shown:
   * unfolded under it (the view's, saved; not an undo step) */
  struct DAW_TRACK **takes;
  size_t n_takes;
  int takes_shown;
  uint8_t picked; /* the Arrangement's selection one by one: never saved */
  /* its automation lanes (d5c): its devices' parameters, its mixer's */
  DAW_ENVELOPE **envs;
  size_t n_envs;
  /* frozen (d9e, Ableton's): what its devices gave before its fader,
   * rendered from the song's first frame into a sample (the project's),
   * frozen_frames of it -- the tail's too -- played instead of its clips
   * and devices (out of the plan), its mixer and sends as before; NULL
   * not frozen. A MIDI or audio track's only. */
  DAW_SAMPLE *frozen;
  int64_t frozen_frames;
} DAW_TRACK;

/* A MIDI controller learned onto a parameter (MIDI learn; control.h):
 * a CC's value -- or a 14-bit pair's, CC n (MSB) with n + 32 (LSB) --
 * sweeps it between min and max as a macro's does; a note's on toggles
 * it between them (its off does nothing). A learned controller is the
 * mapping's alone: the track's instruments no longer get it. */
typedef enum {
  DAW_LEARN_CC,
  DAW_LEARN_CC14,
  DAW_LEARN_NOTE,
} DAW_LEARN_KIND;

typedef struct {
  uint8_t kind;    /* DAW_LEARN_KIND */
  uint8_t channel; /* 0-15 */
  uint8_t number;  /* the CC (a pair's MSB), the note */
  uint8_t msb;     /* CC14: the last MSB seen (the resolver's own) */
  uint8_t by_id;   /* a placeholder's, read from a file (DAW_ENVELOPE's):
                    * param is the plugin's id, inert until it's scanned */
  uint32_t device; /* the target's id */
  uint32_t param;
  float min, max;
} DAW_LEARN;

/* a plugin a placeholder device stands for (missing.h; d3e): what a
 * host would load it by, and its state as the file it came in (the
 * project's copy, NULL none) */
typedef struct {
  char *format; /* "vst3", "clap", "vst2", "au" */
  char *name;   /* "Serum 2" */
  char *vendor; /* "" if unknown */
  char *id;     /* the format's id (a VST3 class id, a CLAP id) */
  char *state;  /* a path */
  /* its knobs as picked (DAW_DEVICE's shown, configured), by the
   * plugin's parameter ids: kept for when it loads */
  uint32_t *shown;
  size_t n_shown;
  int configured;
} DAW_PLUGIN;

/* a named place on the timeline (the Arrangement's ruler; d3e) */
typedef struct {
  int64_t tick;
  char *name;
} DAW_MARKER;

/* the song's info (FL's project info; the tags an export carries): a
 * string each, NULL unset. The year and the track number are text as
 * typed. Saved; set with daw_edit_name (an undo step) or, building a
 * project, daw_project_set_info. */
typedef enum {
  DAW_INFO_TITLE,
  DAW_INFO_ARTIST,
  DAW_INFO_ALBUM,
  DAW_INFO_GENRE,
  DAW_INFO_YEAR,
  DAW_INFO_TRACK,
  DAW_INFO_COMMENT,
  DAW_INFO_COPYRIGHT,
  DAW_INFO_URL,
  DAW_INFO_FIELDS,
} DAW_INFO;

/* a view's grid (ui/arrange/arrange.h's, Ableton's): adaptive, its lines at
 * least a width's columns apart (0 narrowest .. 4 widest), or fixed (> 0
 * a 1/fixed note, < 0 -fixed bars); triplets; snapping. The project keeps
 * the Arrangement's and the piano roll's as it keeps the folds (saved,
 * not undo steps). */
typedef struct {
  int fixed;
  int width;
  int triplet;
  int snap;
} DAW_GRIDSET;

typedef struct {
  uint32_t rate;
  DAW_TEMPO_MAP tempo;
  /* the song's key (engine/scale.h): its root (0 C .. 11 B), its scale
   * (0 none), and whether the piano roll keeps notes in it */
  int key_root, key_scale, key_lock;
  DAW_GRIDSET grid_arrange, grid_roll;
  /* the selected track's lane enlarged (Bitwig's Auto Zoom; the view's,
   * saved, not an undo step) */
  int lane_zoom;
  /* how waveforms are drawn (the view's, saved, not undo steps): a linear
   * height times wave_zoom (0: 1), or by dB over the last 60 */
  float wave_zoom;
  int wave_log;
  int tempo_lane; /* the Arrangement's tempo lane shown (saved, no undo) */
  /* the loop brace, [loop[0], loop[1]) in ticks, and whether playback
   * loops over it (saved, an undo step) */
  int64_t loop[2];
  int looping;
  /* Reduced Latency When Monitoring (d9c, Ableton's; off by default):
   * a monitored track isn't delayed to the others live (plan.c's
   * compensate; saved, no undo) */
  int reduced_latency;
  /* a freeze's tail (d9e): 0 auto -- until it's silent or as long as
   * its devices say, whichever's first -- else this many ms (saved, no
   * undo) */
  uint32_t freeze_tail_ms;
  int64_t length; /* ticks: where the song ends (notes are cut there) */
  DAW_TRACK **tracks;
  size_t n_tracks;
  DAW_CHAIN master;
  DAW_SAMPLE **samples;
  size_t n_samples;
  /* the clips' renders (engine/tonal.h; not saved): each its own sample
   * (no path), what it was made from (its key), the last song installed
   * that played it (the engine's generation) */
  struct DAW_TONAL_RENDER *renders;
  size_t n_renders, cap_renders;
  DAW_KEYMAP **keymaps;
  size_t n_keymaps;
  DAW_LEARN *learn;
  size_t n_learn, cap_learn;
  DAW_PLUGIN **plugins;
  size_t n_plugins;
  /* the bridged devices' data (bridge.h: a VST3 plugin's state) */
  DAW_BRIDGE_DATA **bridges;
  size_t n_bridges;
  DAW_MARKER *markers; /* by tick */
  size_t n_markers, cap_markers;
  /* the MIDI outputs the clock goes to (m4b), by port name, whether a
   * MIDI Out sends there or not (saved, not an undo step) */
  char **clock_ports;
  size_t n_clock_ports;
  char *info[DAW_INFO_FIELDS];
} DAW_PROJECT;

/* 120 BPM in 4/4, nothing in it; NULL out of memory */
DAW_PROJECT *daw_project_new(uint32_t rate);
void daw_project_free(DAW_PROJECT *project);
/* field's key in project.json ("title", "artist", ...); NULL past them */
const char *daw_info_key(DAW_INFO field);
/* field set to a copy of `text`, blanks at its ends trimmed (empty: unset); 0
 * out of memory, the field as it was */
int daw_project_set_info(DAW_PROJECT *project, DAW_INFO field,
                         const char *text);
/* whether the clock goes to port; it turned on or off there (0 out of
 * memory, `project` as it was) */
int daw_project_clock(const DAW_PROJECT *project, const char *port);
int daw_project_set_clock(DAW_PROJECT *project, const char *port, int on);

/* a track at the end, inside group `parent` (-1: the master); NULL if
 * parent isn't a group track. A return track goes at the very end (in
 * the master; NULL past DAW_SENDS of them), any other before the
 * returns. */
DAW_TRACK *daw_track_add(DAW_PROJECT *project, const char *name,
                         DAW_TRACK_KIND kind, int parent);
int daw_track_index(const DAW_PROJECT *project, const DAW_TRACK *track);
/* the first return track's index (n_tracks: none), how many there are,
 * track i's return order (-1: not one), return k's track index */
size_t daw_project_first_return(const DAW_PROJECT *project);
int daw_project_returns(const DAW_PROJECT *project);
int daw_return_order(const DAW_PROJECT *project, int i);
int daw_return_track(const DAW_PROJECT *project, int idx);
/* where track i's output is summed: its group's index, a return's the
 * group it goes into (its `into`, while that's a group track); -1 the
 * master */
int daw_track_up(const DAW_PROJECT *project, int i);
/* track i's send into return `idx` is heard: a return's only into those
 * after it; one into a group only from inside it (not the group
 * itself), or from a return into it or into a group inside it */
int daw_send_reaches(const DAW_PROJECT *project, int i, int idx);

/* a device of type id at the end of a chain, its parameters at their
 * defaults; NULL for an unknown id */
DAW_DEVICE *daw_chain_add(DAW_CHAIN *chain, const char *id);

/* the same at index at (clamped to the end), the rest moved along */
DAW_DEVICE *daw_chain_insert(DAW_CHAIN *chain, size_t at, const char *id);
/* the device at index at gone, freed (racks with their chains); the
 * mappings onto it go with daw_project_prune */
void daw_chain_remove(DAW_CHAIN *chain, size_t at);
/* the device at index at put into a rack of its own (Ableton's ctrl+G:
 * an instrument rack around an instrument or an instrument rack, a MIDI
 * Effect Rack around a MIDI effect or one, an effect rack around the
 * rest) in its place, in a chain named after
 * it; the rack, or NULL out of memory. The device keeps its id (a plan
 * keeps its instance). */
DAW_DEVICE *daw_chain_group(DAW_CHAIN *chain, size_t at);
/* the device at index at out of its chain, not freed (the undo history
 * keeps it); NULL if there's none */
DAW_DEVICE *daw_chain_detach(DAW_CHAIN *chain, size_t at);
/* a detached device back at index at (<= n_devices); 0 out of memory */
int daw_chain_attach(DAW_CHAIN *chain, size_t at, DAW_DEVICE *device);
/* a device, a chain (a rack's, malloc'd), a track, a clip freed with all
 * they hold: what's detached and no longer wanted (a NULL clip: nothing) */
void daw_device_free(DAW_DEVICE *device);
/* d's port (a copy; NULL or "" none); 0 out of memory (d's as it was) */
int daw_device_set_port(DAW_DEVICE *device, const char *port);
/* d's audio source (a copy of source; NULL or "" none), its first
 * channel and how many (1 or 2); 0 out of memory (d's as it was) */
int daw_device_set_audio(DAW_DEVICE *device, const char *source,
                         uint32_t channel, uint32_t channels);
void daw_chain_free(DAW_CHAIN *chain);
void daw_track_free(DAW_TRACK *track);
void daw_clip_free(DAW_CLIP *clip);
/* a rack's chains and then its returns (d5b), as one list: what a walk
 * over everything inside it goes through */
static inline size_t daw_rack_inner_n(const DAW_DEVICE *device) {
  return device->n_chains + device->n_returns;
}
static inline DAW_CHAIN *daw_rack_inner(const DAW_DEVICE *device, size_t idx) {
  return idx < device->n_chains ? device->chains[idx]
                                : device->returns[idx - device->n_chains];
}

/* a rack's chain out and back, as daw_chain_detach / attach */
DAW_CHAIN *daw_rack_detach_chain(DAW_DEVICE *rack, size_t at);
int daw_rack_attach_chain(DAW_DEVICE *rack, size_t at, DAW_CHAIN *chain);
/* a drum rack's return at the end (named, empty; NULL past DAW_SENDS
 * or out of memory); out and back as a chain */
DAW_CHAIN *daw_rack_add_return(DAW_DEVICE *rack, const char *name);
DAW_CHAIN *daw_rack_detach_return(DAW_DEVICE *rack, size_t at);
int daw_rack_attach_return(DAW_DEVICE *rack, size_t at, DAW_CHAIN *chain);
/* track at out of the project, the later tracks' parents following;
 * NULL for a group with tracks still in it */
DAW_TRACK *daw_track_detach(DAW_PROJECT *project, size_t at);
/* a detached track back at index at, its parent an index before it (as
 * it is in the project with `track` there); 0 if it isn't, out of memory */
int daw_track_attach(DAW_PROJECT *project, size_t at, DAW_TRACK *track);
/* a take lane named name at the end of t's (its kind); NULL out of
 * memory */
DAW_TRACK *daw_take_add(DAW_TRACK *track, const char *name);
/* a take lane out of `track` and back */
DAW_TRACK *daw_take_detach(DAW_TRACK *track, size_t at);
int daw_take_attach(DAW_TRACK *track, size_t at, DAW_TRACK *lane);
/* a clip out of its track and back */
DAW_CLIP *daw_clip_detach(DAW_TRACK *track, size_t at);
int daw_clip_attach(DAW_TRACK *track, size_t at, DAW_CLIP *clip);
/* a device by id anywhere in the project; NULL if none */
DAW_DEVICE *daw_project_device(DAW_PROJECT *project, uint32_t id);
/* the rack whose chain (or return) has `mixer`, its daw_rack_inner index
 * in *index; NULL: `mixer` is a track's or the master's */
DAW_DEVICE *daw_project_chain_rack(DAW_PROJECT *project, const DAW_MIXER *mixer,
                                   size_t *index);
/* whether the device with id is inside rack (in a chain of it, at any
 * depth) */
int daw_rack_holds(const DAW_DEVICE *rack, uint32_t id);

/* how many of a rack's chains its split feeds (the first ones): all of
 * them whole, a band each up to DAW_RACK_BANDS_MAX, 2 mid / side or left
 * / right */
size_t daw_rack_parts(const DAW_DEVICE *rack);
/* the mappings, modulators' routes and learned controllers whose target
 * is gone, dropped */
void daw_project_prune(DAW_PROJECT *project);
/* the chain holding `device` anywhere in the project (a track's, a rack's, the
 * master's), `device`'s index in it, and the track it's on (-1 the master);
 * NULL if it isn't there */
DAW_CHAIN *daw_project_find(DAW_PROJECT *project, const DAW_DEVICE *device,
                            size_t *at, int *track);

/* a chain at the end of rack `device`'s; NULL if `device` isn't a rack */
DAW_CHAIN *daw_rack_add_chain(DAW_DEVICE *device, const char *name);
/* a drum pad: a chain taking note alone, playing it as C3 (60) */
DAW_CHAIN *daw_rack_add_pad(DAW_DEVICE *device, const char *name, uint8_t note);

/* input bus `bus` of `device` fed from track `from` (NULL: none) at tap; 0 if
 * `device` has no such aux input (a placeholder takes any bus past its main
 * one: kept for the plugin it stands for) */
int daw_device_route(DAW_DEVICE *device, uint32_t bus, const DAW_TRACK *from,
                     DAW_TAP tap);

/* by name; 0 if the device has none */
int daw_device_set(DAW_DEVICE *device, const char *param, float value);

/* d's groups folded as its type starts them (DAW_DEVICE_TYPE.folded),
 * from its parameters now; what daw_chain_add does */
void daw_device_fold_default(DAW_DEVICE *device);

/* parameter i's place among `device`'s picked knobs, -1 not there; picked (at
 * the end) or not -- device configured from then on. 0 out of memory */
int daw_device_shown(const DAW_DEVICE *device, uint32_t i);
int daw_device_show(DAW_DEVICE *device, uint32_t i, int on);

/* whether `device` stands for a plugin that can't be played (missing.h: its
 * data the DAW_PLUGIN) */
int daw_device_missing(const DAW_DEVICE *device);
/* `type` is a placeholder's type ("daw.missing", "daw.missing_instrument") */
int daw_type_missing(const DAW_DEVICE_TYPE *type);
/* what the screen calls `device` into buf: a placeholder by its plugin
 * ("Serum 2 (vst3, missing)"), the rest by their type's name */
const char *daw_device_title(const DAW_DEVICE *device, char *buf, size_t cap);

/* a track's colour set (DAW_TRACK.color's flag) */
#define DAW_COLOR_SET 0x1000000u
/* the colour track i shows: its own, else its nearest group's that has
 * one; 0 none */
uint32_t daw_track_color(const DAW_PROJECT *project, size_t i);
/* "#rrggbb" (the # optional, either case) as a colour set; 0 if it isn't
 * one */
uint32_t daw_color_parse(const char *text);

DAW_CLIP *daw_clip_add(DAW_TRACK *track, int64_t start, int64_t length);
/* an audio clip of sample s from its frame offset (no gain, the default
 * fades: DAW_CLIP_FADE_MS each, a click's worth); NULL out of memory */
#define DAW_CLIP_FADE_MS 4
DAW_CLIP *daw_clip_add_audio(DAW_TRACK *track, int64_t start, int64_t length,
                             const DAW_SAMPLE *sample, int64_t offset,
                             uint32_t rate);
void daw_peaks_free(DAW_PEAKS *peaks);
/* a warp marker at tick (from c's start) pinning frame, kept in order:
 * its index, -1 if it would cross another (a tick or a frame not
 * between its neighbours'), the clip holds DAW_CLIP_MARKERS_MAX or out
 * of memory */
int daw_clip_marker_add(DAW_CLIP *clip, int64_t tick, int64_t frame);
void daw_clip_marker_remove(DAW_CLIP *clip, size_t i);
int daw_clip_note(DAW_CLIP *clip, int64_t start, int64_t length, uint8_t pitch,
                  float velocity);

/* a lane's kind as the file names it ("cc", "cc14", "rpn", "nrpn", "bend",
 * "pressure", "program"; NULL another), and back (-1 unknown) */
const char *daw_clip_ctl_kind_id(uint8_t kind);
int daw_clip_ctl_kind_of(const char *id);
/* whether (kind, number) is a controller lane a clip can have */
int daw_clip_ctl_lane_ok(uint8_t kind, uint16_t number);
/* a point at tick in the lane (kind, number), value 0..1 (clamped), a
 * straight segment after it: after any already at tick, a third at one
 * tick replacing the second; its index, -1 a lane it can't have or out of
 * memory */
int daw_clip_ctl_add(DAW_CLIP *clip, uint8_t kind, uint16_t number,
                     int64_t tick, float value);
void daw_clip_ctl_remove(DAW_CLIP *clip, size_t i);
/* the lane's points: the first's index, how many (0: none, *first where
 * they'd go) */
size_t daw_clip_ctl_lane(const DAW_CLIP *clip, uint8_t kind, uint16_t number,
                         size_t *first);
/* a lane's value (0..1) at tick from its `count` points -- the first's before
 * it, the last's after it, a program's held -- -1 when it has none */
double daw_clip_ctl_at(const DAW_CLIP_CTL *point, size_t count, int64_t tick);
/* from's lanes over [lo, hi) of its ticks into to, `shift` earlier: the
 * points inside, and where a cut falls inside a lane (points either side
 * of it) a point there with the value there (approached from inside the
 * range), its segment's shape and curve carried on -- a curve cut is
 * bent over its new length. INT64_MIN / INT64_MAX: no cut. 0 out of
 * memory */
int daw_clip_ctl_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift);
/* `clip`'s lanes cut at tick: the points before it kept, a point at it where a
 * lane goes on past it; 0 out of memory (`clip` as it was) */
int daw_clip_ctl_keep_before(DAW_CLIP *clip, int64_t tick);
/* the resolution a lane's kind is sent at: 127 or 16383 steps (a 14-bit
 * CC's, an RPN's or NRPN's, a bend's) */
uint32_t daw_clip_ctl_steps(uint8_t kind);
/* a lane's `value` (0..1) as the event it sends: its step's (0..steps)
 * value in `event` (a bend -1..1, 0 at rest; a program's number); the step */
uint32_t daw_clip_ctl_event(uint8_t kind, uint16_t number, double value,
                            DAW_CTL_EVENT *event);

/* --- its notes' expressions (DAW_NOTE_EXPR), noteex.c --- */

/* "pitch", "pressure", "timbre" (the file's); -1 for none */
const char *daw_expr_id(uint8_t dim);
int daw_expr_of(const char *id);
/* a dimension's value clamped to its range */
float daw_expr_clamp(uint8_t dim, float value);
/* note i's key, a new one made when it has none (the clip's highest + 1) */
uint32_t daw_note_ex_key(DAW_CLIP *clip, size_t i);
/* key's points of dimension dim: how many, the first's index in *first
 * (where they'd go when none) */
size_t daw_note_ex_lane(const DAW_CLIP *clip, uint32_t key, uint8_t dim,
                        size_t *first);
/* a point at tick (from the note's start) of note key's dim, its value
 * clamped, a straight segment after it: after any at tick, a third at one
 * tick replacing the second; its index, -1 a dimension that isn't one or
 * out of memory */
int daw_note_ex_add(DAW_CLIP *clip, uint32_t key, uint8_t dim, int64_t tick,
                    float value);
/* a curve's value at tick of its `count` points; its rest (0) for none */
double daw_note_ex_at(const DAW_NOTE_EXPR *expr, size_t count, int64_t tick);
/* note's value of dim at tick, its rest when it has none */
double daw_note_ex_value(const DAW_CLIP *clip, const DAW_NOTE *note,
                         uint8_t dim, int64_t tick);
/* whether note has a curve at all */
int daw_note_ex_has(const DAW_CLIP *clip, const DAW_NOTE *note);
/* `note` (a note of from, by value: from may be to) into to at start with its
 * curves, under a new key of to's; 0 out of memory */
int daw_clip_note_copy(DAW_CLIP *to, const DAW_CLIP *from, DAW_NOTE note,
                       int64_t start);
/* the points no note of `clip` has a key for taken out (what deleted notes
 * left); how many */
size_t daw_note_ex_prune(DAW_CLIP *clip);

/* --- a clip's SysEx (DAW_CLIP_SYSEX), clipsx.c --- */

/* the message `bytes` (len of them, checked whole) at tick, after any already
 * there; its index, -1 not one or out of memory */
int daw_clip_sysex_add(DAW_CLIP *clip, int64_t tick, const uint8_t *bytes,
                       uint32_t len);
void daw_clip_sysex_remove(DAW_CLIP *clip, size_t i);
/* message i to tick (after any already there): its index now */
size_t daw_clip_sysex_move(DAW_CLIP *clip, size_t i, int64_t tick);
/* message i's bytes */
const uint8_t *daw_clip_sysex_bytes(const DAW_CLIP *clip, size_t i);
/* the message nearest tick within `near` ticks of it (the first of those
 * at one tick), -1 none */
int daw_clip_sysex_at(const DAW_CLIP *clip, int64_t tick, int64_t near);
/* from's messages at ticks in [lo, hi) into to, `shift` earlier; 0 out of
 * memory */
int daw_clip_sysex_copy(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                        int64_t hi, int64_t shift);
/* c's messages from tick on dropped */
void daw_clip_sysex_keep_before(DAW_CLIP *clip, int64_t tick);

/* takes frames (malloc'd, interleaved) into the project, freeing them on
 * failure */
DAW_SAMPLE *daw_sample_add(DAW_PROJECT *project, const char *path,
                           float *frames, uint32_t frame_count, uint32_t rate,
                           uint32_t channels);

/* a plugin's description in the project (the strings copied, NULL ones
 * as ""; no state); NULL out of memory */
DAW_PLUGIN *daw_plugin_add(DAW_PROJECT *project, const char *format,
                           const char *name, const char *vendor,
                           const char *id);
/* a bridged device's data in the project: a copy of the state (NULL:
 * none -- fresh, its values the plugin's own to read back); NULL out of
 * memory */
DAW_BRIDGE_DATA *daw_bridge_data_add(DAW_PROJECT *project, const void *state,
                                     size_t len);
/* a marker at tick, kept in order (after any already there); 0 out of
 * memory */
int daw_marker_add(DAW_PROJECT *project, int64_t tick, const char *name);

/* an empty keymap in the project (no envelope asked for); NULL out of
 * memory */
DAW_KEYMAP *daw_keymap_add(DAW_PROJECT *project, const char *name);
/* where `keymap` came from (path copied); 0 out of memory */
int daw_keymap_source(DAW_KEYMAP *keymap, DAW_KEYMAP_SOURCE source,
                      const char *path);
/* what `keymap` (from's: a scratch project a loader's thread filled) holds,
 * moved into into (`project`'s placeholder, u1c): its regions, envelope and
 * source; each sample they play moved into `project` -- or `project`'s own
 * whole one of the same path instead -- and into's loading 0. 0 out of memory
 * (nothing moved) */
int daw_keymap_take(DAW_PROJECT *project, DAW_KEYMAP *into, DAW_PROJECT *from,
                    DAW_KEYMAP *keymap);
/* a region at the end, at the defaults (every key and velocity, root
 * C3 = 60, no loop, a semitone a key, full velocity tracking, always);
 * NULL out of memory or at DAW_KEYMAP_MAX */
DAW_REGION *daw_keymap_region(DAW_KEYMAP *keymap, const DAW_SAMPLE *sample);

#endif
