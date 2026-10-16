#ifndef DAW_MODEL_H
#define DAW_MODEL_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "tempo.h"

/* The project as edited: Ableton's model (notes/daw.md in ctui-wm,
 * "Groups, racks, macros").
 *
 * - Tracks in arranger order; a track's `parent` is the group track it
 *   sits in (-1: the master), and a group precedes its children. A
 *   group sums its children, then runs its own chain; groups nest.
 * - Every track has a chain: devices in series, an instrument at the
 *   head of a MIDI track's, and a mixer (volume, pan, mute, solo).
 * - A rack is a device holding parallel chains, each with its own mixer
 *   and zones (key, velocity, chain selector); racks nest.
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
} DAW_NOTE;

typedef struct {
  int64_t start;  /* ticks on the timeline */
  int64_t length; /* ticks; notes past it are cut there */
  DAW_NOTE *notes;
  size_t n_notes, cap_notes;
} DAW_CLIP;

typedef struct {
  float volume; /* linear gain, 1 = 0 dB */
  float pan;    /* -1..1, a balance (udsp_pan_gains' UDSP_PAN_BALANCE) */
  int mute, solo;
} DAW_MIXER;

/* audio a device plays (a sampler's sample), decoded whole, at its own
 * rate; the project's, shared by any number of devices */
typedef struct {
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
} DAW_SAMPLE;

/* A sampler's map (daw.sampler, the d2e sampler): regions, each a
 * sample answering a range of keys and velocities -- SFZ's model
 * (src/import/sfz.c reads it, folder.c makes one from a folder's names).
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

typedef struct {
  char *name;
  DAW_REGION *regions;
  size_t n_regions, cap_regions;
  /* the envelope the file asks for (SFZ's ampeg_*, seconds and 0..1),
   * a sampler's knobs set from it on load; < 0 where it says nothing */
  float attack, decay, sustain, release;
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
};

typedef enum {
  DAW_TRACK_MIDI,
  DAW_TRACK_GROUP,
} DAW_TRACK_KIND;

typedef struct {
  uint32_t id;
  char *name;
  DAW_TRACK_KIND kind;
  int parent; /* a group track's index, -1 for the master */
  DAW_CHAIN chain;
  DAW_CLIP **clips;
  size_t n_clips;
} DAW_TRACK;

typedef struct {
  uint32_t rate;
  DAW_TEMPO_MAP tempo;
  int64_t length; /* ticks: where the song ends (notes are cut there) */
  DAW_TRACK **tracks;
  size_t n_tracks;
  DAW_CHAIN master;
  DAW_SAMPLE **samples;
  size_t n_samples;
  DAW_KEYMAP **keymaps;
  size_t n_keymaps;
} DAW_PROJECT;

/* 120 BPM in 4/4, nothing in it; NULL out of memory */
DAW_PROJECT *daw_project_new(uint32_t rate);
void daw_project_free(DAW_PROJECT *p);

/* a track at the end, inside group `parent` (-1: the master); NULL if
 * parent isn't a group track */
DAW_TRACK *daw_track_add(DAW_PROJECT *p, const char *name, DAW_TRACK_KIND kind,
                         int parent);
int daw_track_index(const DAW_PROJECT *p, const DAW_TRACK *t);

/* a device of type id at the end of a chain, its parameters at their
 * defaults; NULL for an unknown id */
DAW_DEVICE *daw_chain_add(DAW_CHAIN *c, const char *id);

/* the same at index at (clamped to the end), the rest moved along */
DAW_DEVICE *daw_chain_insert(DAW_CHAIN *c, size_t at, const char *id);
/* the device at index at gone, freed (racks with their chains) */
void daw_chain_remove(DAW_CHAIN *c, size_t at);
/* the chain holding d anywhere in the project (a track's, a rack's, the
 * master's), d's index in it, and the track it's on (-1 the master);
 * NULL if it isn't there */
DAW_CHAIN *daw_project_find(DAW_PROJECT *p, const DAW_DEVICE *d, size_t *at,
                            int *track);

/* a chain at the end of rack d's; NULL if d isn't a rack */
DAW_CHAIN *daw_rack_add_chain(DAW_DEVICE *d, const char *name);
/* a drum pad: a chain taking note alone, playing it as C3 (60) */
DAW_CHAIN *daw_rack_add_pad(DAW_DEVICE *d, const char *name, uint8_t note);

/* input bus `bus` of d fed from track `from` (NULL: none) at tap; 0 if d
 * has no such aux input */
int daw_device_route(DAW_DEVICE *d, uint32_t bus, const DAW_TRACK *from,
                     DAW_TAP tap);

/* by name; 0 if the device has none */
int daw_device_set(DAW_DEVICE *d, const char *param, float v);

DAW_CLIP *daw_clip_add(DAW_TRACK *t, int64_t start, int64_t length);
int daw_clip_note(DAW_CLIP *c, int64_t start, int64_t length, uint8_t pitch,
                  float velocity);

/* takes frames (malloc'd, interleaved) into the project, freeing them on
 * failure */
DAW_SAMPLE *daw_sample_add(DAW_PROJECT *p, const char *path, float *frames,
                           uint32_t frame_count, uint32_t rate,
                           uint32_t channels);

/* an empty keymap in the project (no envelope asked for); NULL out of
 * memory */
DAW_KEYMAP *daw_keymap_add(DAW_PROJECT *p, const char *name);
/* a region at the end, at the defaults (every key and velocity, root
 * C3 = 60, no loop, a semitone a key, full velocity tracking, always);
 * NULL out of memory or at DAW_KEYMAP_MAX */
DAW_REGION *daw_keymap_region(DAW_KEYMAP *k, const DAW_SAMPLE *s);

#endif
