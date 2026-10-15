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
  float *frames; /* interleaved */
  uint32_t frame_count, rate, channels;
} DAW_SAMPLE;

typedef struct DAW_CHAIN DAW_CHAIN;

typedef struct {
  uint32_t id;
  const DAW_DEVICE_TYPE *type;
  float *params; /* type->n_params */
  const DAW_SAMPLE *sample;
  int bypass;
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

/* a chain at the end of rack d's; NULL if d isn't a rack */
DAW_CHAIN *daw_rack_add_chain(DAW_DEVICE *d, const char *name);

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

#endif
