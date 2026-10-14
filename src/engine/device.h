#ifndef DAW_DEVICE_H
#define DAW_DEVICE_H

#include <stddef.h>
#include <stdint.h>

/* The device ABI: what an instrument or effect in a chain is to the
 * engine. A vtable over caller-owned state, shaped so a later bridge
 * (CLAP, VST3) is one more implementation of it: an instance is
 * size() bytes the engine allocates (zeroed) when it builds a plan,
 * init() seats it, set_param() takes the parameters, note() the notes
 * (instruments), process() a block. process() runs on the render thread
 * (realtime from d1): no allocation, no locks, no I/O.
 *
 * Racks are devices too (role DAW_ROLE_RACK) but have no vtable of
 * their own: the plan builder (plan.c) turns a rack's parallel chains
 * into buffer copies, the chains' devices and a sum. */

#define DAW_MAX_BLOCK 1024 /* frames per process() call, at most */

typedef enum {
  DAW_ROLE_INSTRUMENT, /* notes in, a block out (overwritten) */
  DAW_ROLE_EFFECT,     /* a block in place */
  DAW_ROLE_RACK,       /* parallel chains: plan.c */
} DAW_ROLE;

typedef struct {
  const char *name;
  const char *unit; /* "Hz", "ms", "" */
  float min, max, def;
} DAW_PARAM_INFO;

typedef struct {
  uint8_t on;     /* 1 note on, 0 note off */
  uint8_t pitch;  /* MIDI note */
  float velocity; /* 0..1 */
} DAW_NOTE_EVENT;

typedef struct {
  const char *id;   /* stable, what a project names: "udsp.svf" */
  const char *name; /* shown */
  DAW_ROLE role;
  uint32_t n_params;
  const DAW_PARAM_INFO *params;
  /* bytes of state for an instance at this rate */
  size_t (*size)(uint32_t rate);
  /* st is zeroed; data is what the device was given (a sample) or NULL;
   * every parameter is set with set_param() right after */
  void (*init)(void *st, uint32_t rate, const void *data);
  void (*set_param)(void *st, uint32_t id, float v);
  void (*note)(void *st, const DAW_NOTE_EVENT *ev);
  /* frames (<= DAW_MAX_BLOCK) interleaved stereo frames: in place, or
   * overwritten by an instrument */
  void (*process)(void *st, float *io, uint32_t frames);
} DAW_DEVICE_TYPE;

/* the built-in devices (devices.c); NULL for an unknown id */
const DAW_DEVICE_TYPE *daw_device_type(const char *id);
const DAW_DEVICE_TYPE *daw_device_type_at(size_t i);

/* the rack kinds' ids */
#define DAW_INSTRUMENT_RACK "daw.instrument_rack"
#define DAW_EFFECT_RACK "daw.effect_rack"
/* a rack's parameter 0: the chain selector (0..127) its chains' zones
 * answer */
#define DAW_RACK_SELECTOR 0

#endif
