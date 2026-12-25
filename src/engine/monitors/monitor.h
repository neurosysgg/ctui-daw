#ifndef DAW_MONITOR_H
#define DAW_MONITOR_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "engine/device.h"

/* Monitors: devices that show what passes through them and never touch it.
 * A chain's effect like any other (they go anywhere one goes, racks too),
 * but a process() only reads its io, adds no latency or tail, and never
 * sleeps (DAW_DEVICE_TYPE.monitor: what it shows must fall to silence, not
 * stop).
 *
 * The realtime side does as little as the reading allows. Four of them
 * (spectrum, notes, scope, stereo) copy the block into a ring and that's
 * all: their FFTs run on the UI side for as long as they're on screen
 * (src/ui/monitor.c), so a render or a monitor scrolled away costs a
 * memcpy. Loudness is a measurement of every frame, so it's made here,
 * c-µdsp's meter and true peak on this thread, and its readings published
 * in atomics -- nothing is missed while the screen is busy, and an offline
 * render gets the same figures.
 *
 * Their parameters are the display's: the screen reads them from the model
 * and nothing in the engine follows them, but for Loudness's two below. */

/* frames a tap's ring holds: more than the longest analysis (the notes'
 * 4 x 8192), and a screen a second late still reads whole frames */
#define DAW_MON_RING_FRAMES 65536u

/* one writer, the realtime thread; any reader: every sample relaxed, so a
 * reader lapped by the writer reads a later sample, never a torn one */
typedef struct {
  _Atomic uint64_t written; /* frames ever */
  _Atomic uint32_t data[2 * DAW_MON_RING_FRAMES];
} DAW_MON_RING;

/* the newest frames of ring into out (interleaved; zeros for what was never
 * written); the frames ever written, for the next read's "since" */
uint64_t daw_mon_ring_read(const DAW_MON_RING *ring, float *out,
                           uint32_t frames);
uint64_t daw_mon_ring_written(const DAW_MON_RING *ring);

/* a tap monitor's ring, from daw_plan_state()'s state (NULL: not a tap) */
const DAW_MON_RING *daw_mon_ring(const DAW_DEVICE_TYPE *type,
                                 const void *state);

/* a device's own small ring, for a picture of what it puts out (an EQ's
 * spectrum behind its curve): written only while watched -- the UI side
 * sets watch to the frames it wants written yet (half a second, every
 * frame it shows it), the realtime side counts them down -- so a device
 * no screen shows costs a load a block. The same protocol as the ring's
 * otherwise; DAW_MON_TAP_FRAMES the spectrum's shortest analysis */
#define DAW_MON_TAP_FRAMES 8192u
typedef struct {
  _Atomic uint64_t written;
  _Atomic uint32_t watch;
  _Atomic uint32_t data[2 * DAW_MON_TAP_FRAMES];
} DAW_MON_TAP;

/* the realtime side's: io's frames (interleaved) in, if watched */
void daw_mon_tap_write(DAW_MON_TAP *tap, const float *io, uint32_t frames);
/* the UI side's: frames more wanted; the newest frames (<= the tap's) into
 * out, zeros for what was never written; the frames ever written */
void daw_mon_tap_watch(DAW_MON_TAP *tap, uint32_t frames);
uint64_t daw_mon_tap_read(const DAW_MON_TAP *tap, float *out, uint32_t frames);

/* --- Loudness ------------------------------------------------------------ */

enum { LM_TARGET, LM_HISTORY, LM_RUN, LM_RESET_PLAY, LM_PARAMS };
enum { LM_RUN_PLAYING, LM_RUN_ALWAYS }; /* LM_RUN's values */

typedef struct {
  float momentary, shortterm, integrated; /* LUFS; -INFINITY no reading */
  float range;                            /* LU */
  float true_peak;                        /* dBTP since the reset */
  float max_momentary, max_short;         /* LUFS since the reset */
} DAW_MON_LOUDNESS;

/* the readings as of the last 100 ms' end */
void daw_mon_loudness_read(const void *state, DAW_MON_LOUDNESS *out);
/* any thread's: the program forgotten, from the next process */
void daw_mon_loudness_reset(const void *state);

/* --- the displays' parameters -------------------------------------------- */

enum {
  SP_MODE,
  SP_CHANNEL,
  SP_SIZE,
  SP_FLOOR,
  SP_TILT,
  SP_RELEASE,
  SP_KEYS,
  SP_FREEZE,
  SP_PARAMS
};
enum { SP_BOTH, SP_BARS, SP_WATERFALL };          /* SP_MODE's values */
enum { MON_LR, MON_L, MON_R, MON_MID, MON_SIDE }; /* the channel lists' */

enum { NT_FLOOR, NT_KEY_TIME, NT_CHANNEL, NT_PARAMS };

enum { SC_MODE, SC_TIME, SC_CHANNEL, SC_GAIN, SC_FREEZE, SC_PARAMS };
enum { SC_LOCKED, SC_FREE }; /* SC_MODE's values */
enum { SC_BOTH, SC_MIX };    /* SC_CHANNEL's */

enum { VS_ZOOM, VS_DECAY, VS_PARAMS };

extern const DAW_DEVICE_TYPE daw_mon_loudness_type, daw_mon_spectrum_type,
    daw_mon_notes_type, daw_mon_scope_type, daw_mon_stereo_type;

#endif
