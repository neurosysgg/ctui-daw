#ifndef DAW_PLAN_INTERNAL_H
#define DAW_PLAN_INTERNAL_H

#include "analysis/analyze.h"
#include "engine/automation.h"
#include "engine/clips.h"
#include "engine/control.h"
#include "engine/effects/bands.h"
#include "engine/effects/convolver.h"
#include "engine/effects/fx.h"
#include "engine/effects/rackmix.h"
#include "engine/instruments/sampler_device.h"
#include "engine/midifx/midifx.h"
#include "engine/modulator.h"
#include "engine/pool.h"
#include "engine/profile.h"
#include "engine/stream.h"
#include "fx/gain.h"
#include "synth/smooth.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plan.h"

typedef enum {
  OP_CLEAR,  /* dst = 0 */
  OP_COPY,   /* dst = src */
  OP_DEVICE, /* process dst */
  OP_MIX,    /* dst += src * (gl, gr) */
  OP_SCALE,  /* dst *= (gl, gr) */
  OP_METER,  /* meters[inst] takes src * (gl, gr) */
  OP_AUDIO,  /* dst = audio[inst]'s clips (clips.h) */
  OP_STEM,   /* stems[inst] += src * (gl, gr), when a stem's wanted (d5d) */
  OP_DELAY,  /* dst delayed through delays[inst] (d9b) */
  OP_SPLIT,  /* dst = part `part` of src by `split` (d10d): a band (inst
              * the bands' instance, run at part 0), mid, side, left, right */
  OP_TAKE,   /* dst = the ahead plan's slot inst (plan_ahead.c), as given
              * by daw_plan_takes */
} OP_KIND;

/* a float as bits and back: the screen's atomics (d13) */
static inline uint32_t bits_of(float f) {
  uint32_t bits;
  memcpy(&bits, &f, sizeof bits);
  return bits;
}

static inline float float_of(uint32_t bits) {
  float f;
  memcpy(&f, &bits, sizeof f);
  return f;
}

/* OP_MIX's, OP_SCALE's and OP_METER's gains: (gl, gr), or a fader's
 * live ones (GAIN, by index) -- times a second's (a post-fader send: the
 * send's and the fader's) */
typedef struct {
  OP_KIND kind;
  uint32_t dst, src;
  uint32_t inst; /* OP_DEVICE's instance, OP_METER's meter */
  float gl, gr;
  uint32_t gain, gain2; /* 1 + a GAIN's index; 0: gl, gr / none */
  /* what it is, kept from plan to plan (KEY): the delays put on its
   * buffers are found again by it; OP_STEM's delay (1 + its index) */
  uint64_t key;
  uint32_t delay;
  uint8_t split, part; /* OP_SPLIT's: DAW_RACK_SPLIT_MODE, the chain's */
} OP;

/* what an op writes besides its buffers, per thread (p2): two gliding
 * gains' product, a delayed stem's frames, the devices' unrouted
 * outputs (NULL: none needed) */
typedef struct {
  float *ramp2, *stem_buf, *discard;
} SCRATCH;

/* a task waiting on a device that runs elsewhere (p4: a plugin's helper):
 * its op parked at task_ops[at], the block it was handed, what its
 * process() does after (run_end) */
typedef struct {
  uint32_t task, at;
  DAW_PROCESS pr;
  float peak;
  int sleeps;
} PARK;

/* an effect rack's band split's instance (bands.h): its id the rack's
 * with the top bit set, so the same rack finds it again plan to plan,
 * never a device's */
#define BANDS_ID(rack) ((rack) | 0x80000000u)
/* a MIDI Effect Rack's merge (d11b, midifx.h's daw.notes) the same way */
#define MERGE_ID(rack) ((rack) | 0x40000000u)
/* an effect rack's dry / wet and gain (v4b, rackmix.h's daw.rackmix) */
#define MIX_ID(rack) ((rack) | 0x20000000u)
/* the crossover a dry goes through (a rack's dry_bands): its id the band
 * split's it copies, so that split's points reach it too */
#define DRY_ID(split) ((split) | 0x10000000u)

/* Delay compensation (d9b): a delay line in a buffer's way, n frames,
 * its state (where it is, the frames in it) handed from plan to plan as
 * an instance's is, by its key -- an edit doesn't empty it */
typedef struct {
  uint32_t pos;
  float ring[]; /* n stereo frames */
} DELAY_ST;

typedef struct {
  uint64_t key;
  uint32_t n;
  DELAY_ST *st;
  uint32_t from; /* borrowed: its index in prev (other: in the other) */
  int borrowed, given, other;
  int kept; /* built: from says whose it was (daw_plan_hand_back) */
  /* prev's by the same key at another length (d9c: a latency moved):
   * what it holds copied in by daw_plan_start, then NULL */
  const DELAY_ST *seed;
  uint32_t seed_n;
} DELAY;

/* a key: what an op is (a device by its id, a track's way out or send k,
 * a rack's chain i or its send k, a stem), and which of its buffers a
 * delay is on (the role) */
enum { K_DEVICE = 1, K_OUT, K_SEND, K_CHAIN, K_CHAIN_SEND, K_STEM };
enum { ROLE_SRC = 1, ROLE_DST, ROLE_AUX };

static inline uint64_t key(uint32_t kind, uint32_t id, uint32_t a, uint32_t b) {
  return (uint64_t)kind << 60 | (uint64_t)id << 24 |
         (uint64_t)(a & 0xffffu) << 8 | (b & 0xffu);
}

static inline uint32_t key_id(uint64_t idx) { return (uint32_t)(idx >> 24); }

/* a buffer's latency while the passes are worked out: nothing in it yet
 * (silence goes with any) */
#define LAT_NONE (-1)
/* the longest delay put in (frames): past it a path stays early */
#define DELAY_MAX (1u << 20)

/* a track's or the master's fader and pan, live (d5a): the gains its
 * ops take, gliding GLIDE_MS to a value set while it plays; while they
 * glide, a process's gains frame by frame (ramp: left, then right).
 * A rack chain's (d9a) the same, by its rack and its daw_rack_inner
 * index. Whether it's heard (mute, solo, the selector) scales the ones
 * that follow it -- a fader, a send taken before the fader (one after
 * it has the fader's) -- so nothing heard or not leaves the plan. */
#define GLIDE_MS 20
typedef struct {
  uint32_t track_id; /* 0 the master (or a chain's) */
  uint32_t rack;     /* a chain's: its rack's id, else 0 */
  uint32_t chain;    /* a chain's: its daw_rack_inner index */
  uint32_t which;    /* 0 its fader and pan, 1 + k its send k (d5b) */
  int track;         /* a track's index, -1 the master's or a chain's */
  int follows;       /* scaled by on */
  float volume, pan; /* a fader's, the gains made of them (d5c's lanes
                      * move one alone) */
  float level;       /* a send's */
  float on;          /* 1 heard, 0 not */
  UDSP_SMOOTH l, r;
  float *ramp; /* DAW_MAX_BLOCK * 2 */
  int moving;  /* this process's: ramp holds its gains */
  int moved;   /* this process's: a lane moves it (GAIN_EV) */
} GAIN;

/* a lane's move of a GAIN at a frame of this process (automate(): each
 * control period's), made when glide() renders its ramp up to there */
typedef struct {
  uint32_t gain, param, offset;
  float v;
  int first;
} GAIN_EV;

/* what's heard (d9a), the realtime side's copy: the tracks' mute and
 * solo (worked out by Ableton's rules over the tree: below and above
 * the scratch), the rack chains' and returns' mute, solo and selector
 * range */
typedef struct {
  uint32_t id;
  int parent;
  uint8_t ret, mute, solo, below, above, on;
  int64_t lat; /* what its fader's input is late by (d9b) */
  int64_t own; /* of that, its own path's: before it's aligned (d9c) */
} HEARD;

typedef struct {
  uint32_t rack, index; /* daw_rack_inner's */
  float sel_lo, sel_hi;
  uint8_t ret, mute, solo, on;
} CHAIN_HEARD;

/* an automation lane (d5c), compiled: its points in frames, what it
 * moves -- a device's parameter (by id: an instance's or a rack's, as
 * daw_plan_param), or a track's fader, pan or send (its GAIN) -- and the
 * plain value last given (it's given again only when it changes) */
typedef struct {
  int mixer;
  uint32_t device, param;
  uint32_t gain; /* the mixer's: 1 + its GAIN */
  int64_t shift; /* read this many frames back: what it moves hears the
                  * plan's past (d9b) */
  const DAW_PARAM_INFO *info;
  int64_t *frame;
  float *value, *curve;
  uint8_t *shape;
  size_t n;
  float last;
  int given;
} AUTO;

/* an instance's events for its next process(): VST3's IEventList and
 * IParameterChanges, filled on the realtime thread */
#define NOTE_QUEUE 128
#define CTL_QUEUE 128
#define INST_MOUT 256 /* an instrument's MIDI out a block (m4c) */
#define PARAM_QUEUE_MIN 64

typedef struct {
  const DAW_DEVICE_TYPE *type;
  void *st;
  size_t st_size;       /* st's bytes: its type's size() */
  DAW_NOTE_AT *notes;   /* NOTE_QUEUE */
  DAW_PARAM_AT *params; /* param_cap */
  DAW_CTL_AT *ctls;     /* CTL_QUEUE */
  uint32_t n_notes, n_params, param_cap, n_ctls;
  uint32_t id;      /* the device's */
  const void *data; /* the device's (a sample, a keymap) */
  float *shadow;    /* what the instance was given last (the UI's copy) */
  float *live;      /* what it was last told (the realtime side's copy) */
  uint32_t from;    /* borrowed: its index in prev (other: the other's) */
  int borrowed;     /* while building: still prev's */
  int kept;         /* built: from says whose it was (daw_plan_hand_back) */
  int other;        /* borrowed from BUILD.other, not prev */
  int given;        /* a later plan took it: not ours to free */
  /* the frames of delay it adds (its own figure, read when it's made
   * -- a kept instance's as it last said); and what its main input is
   * late by in the plan (d9b) */
  uint32_t latency;
  int64_t in_lat;
  /* daw_plan_sleep's: frames its inputs have been under the threshold
   * (saturating), and whether it's asleep */
  uint32_t quiet;
  int asleep;
  /* the realtime side's: its figure after its last process (d9c), the
   * next build's for a kept instance */
  _Atomic uint32_t now;
  /* its buses: each input's buffer (BUF_MAIN: the op's dst, in place),
   * filled in as it processes */
  uint32_t in_buf[DAW_MAX_BUSES];
  uint32_t n_in, n_out;
  DAW_BUS in[DAW_MAX_BUSES], out[DAW_MAX_BUSES];
  /* its modulated parameters (d13): 1 + a MODT's index each, 0 not
   * modulated; NULL none is. Reached: modulation may give it values (its
   * own, a modulated macro's or split point's) -- a plan keeping it gives
   * it every value again (a route gone would leave it where it was) */
  uint32_t *modt;
  int reached;
  /* an instrument sending to hardware (m4c): its blocks' messages until
   * the plan gathers them (INST_MOUT; at NULL: not one) and its output
   * slot, 1 + it (0 none); one that takes_audio's input slots, 1 + each
   * (0 none), and that input's latency, added to its own (`extra`) */
  DAW_MIDI_OUT mo;
  uint32_t out_slot;
  uint32_t hw[2];
  uint32_t extra;
#ifdef DAW_PROFILE
  DAW_PROF_COUNT prof; /* its process()'s time (profile.h) */
#endif
} INST;

/* an input bus's buffer that is the op's own (io), and "no buffer" */
#define BUF_MAIN (UINT32_MAX - 1)
#define BUF_NONE UINT32_MAX

/* an audio track's clips: its regions (this plan's) and its player (the
 * realtime state, kept from plan to plan as an instance is); its input
 * (the slots its channels come in on, -1 none), monitored and armed as
 * the track says, metered as input meter `track` (its index) */
typedef struct {
  uint32_t track_id, track;
  int slot[2];
  DAW_MONITOR monitor;
  int arm;
  DAW_AUDIO_REGION *regions;
  size_t n;
  DAW_CLIP_PLAYER *st;
  uint32_t from; /* borrowed: its index in prev (other: in the other) */
  int borrowed, given, other;
  int kept; /* built: from says whose it was (daw_plan_hand_back) */
} AUDIO;

/* a kept instance's parameter that changed, for daw_plan_start */
typedef struct {
  uint32_t inst, param;
  float v;
} PENDING;

/* an instrument a track's notes reach, through the zones on the way:
 * the note it gets (a drum pad's play note, -1 the one played), and the
 * choke group it's in (its rack's id, the group, its pad: a note on in
 * one pad of a group chokes the group's other pads); and whose notes
 * those are (d11): 0 the track's own, k + 1 the MIDI effect nodes[k]
 * gives -- a MIDI effect is a node the same way, its zones the ones
 * between it and what it hears */
typedef struct {
  uint32_t track;
  uint32_t inst;
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  int play;
  uint32_t rack, choke, pad;
  uint32_t from;
  uint32_t track_id; /* the track's (0 the master's) */
  /* a MIDI Effect Rack chain's way out (d11b): 1 + its CHAIN_HEARD,
   * whose `on` lets note ons through; 0 always */
  uint32_t gate;
  /* a MIDI effect that sends_midi's: its device's output slot, 1 + it
   * (0 none: what it sends goes nowhere) */
  uint32_t out_slot;
} TARGET;

/* Macros and learned controllers (control.h), compiled. Racks aren't
 * instances: each has its values here, the realtime side's (a note's
 * toggle flips from them), and its mappings, a range of maps[]. A
 * target is an instance or a rack (a macro on an inner rack's macro, or
 * on its own rack's selector), by index.
 *
 * Its modulators (d13): their state (modulator.h), kept from plan to
 * plan by the rack's id as an instance's is; `now` what its parameters
 * are with modulation (what they move, what its modulators read), `live`
 * without (the knob's, a lane's, a macro's). */
typedef struct {
  uint32_t id;
  const DAW_DEVICE_TYPE *type;
  float live[DAW_RACK_ALL_FX];
  float now[DAW_RACK_ALL_FX];
  uint32_t map0, n_maps;
  uint32_t depth; /* racks around it */
  uint32_t *modt; /* DAW_RACK_ALL_FX: INST's */
  DAW_MODS *mods; /* NULL: no routes, nothing ticks */
  uint32_t from;  /* borrowed: its index in prev (other: in the other) */
  int borrowed, given, other;
  int kept; /* built: from says whose it was (daw_plan_hand_back) */
  /* the notes its ear heard (d13b), for the ticks at or after their
   * offsets (NOTE_QUEUE; NULL: no ear) */
  DAW_NOTE_AT *heard;
  uint32_t n_heard;
  /* how late its input is (its inner instances' earliest in_lat): its
   * modulators run on the song's frames that far back and its ear's
   * notes are heard that much later, the way a lane is read (d9b) */
  int64_t shift;
  uint32_t tick; /* its next tick in this process's frames */
} RACK;

typedef struct {
  uint32_t target, param, macro;
  int to_rack;
  float min, max;
  const DAW_PARAM_INFO *info;
} MAP;

typedef struct {
  DAW_LEARN l; /* its own msb: the realtime side's */
  uint32_t target;
  int to_rack;
  const DAW_PARAM_INFO *info;
} LEARN;

/* a macro's fan-out to do: a rack's parameter set */
typedef struct {
  uint32_t rack, index;
  float v;
} WORK;

/* A modulated parameter (d13): an instance's or a rack's (as MAP's
 * target), where it is without modulation (base: what's set, moved as
 * ever -- its knob, its lane, its macro), the value it was last given,
 * and its routes, a range of modr[]. Each tick it's the base's travel
 * plus the routes' modulators times their depths, given when that
 * changed. The racks' come first, outer racks' before inner ones' (a
 * macro moved before what it maps is). */
typedef struct {
  uint32_t target, param;
  int to_rack;
  const DAW_PARAM_INFO *info;
  float base, sent;
  int dirty; /* the base moved since it was given (or never given) */
  uint32_t r0, n_r;
} MODT;

typedef struct {
  uint32_t rack, mod;
  float depth;
} MODR;

/* A rack's modulators' ear (d13b): the notes its envelopes and its
 * retriggers hear -- a track's (by index) from whose node (TARGET's
 * from), through the zones on the way -- for its rack (by id; its index
 * once the racks are made, -1 none: no routes) */
typedef struct {
  uint32_t track, from;
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  uint32_t rack_id;
  int rack;
} EAR;

/* the modulators' clock (d13): frames to the next tick from the next
 * process's start, kept from plan to plan as a delay's state is */
typedef struct {
  uint32_t until;
} MOD_CLOCK;

struct DAW_PLAN {
  OP *ops;
  size_t n_ops, cap_ops;
  /* what op i waits for on other threads (notes/daw-threads.md
   * p0): deps[dep_at[i] .. dep_at[i + 1]], ops before it */
  uint32_t *dep_at, *deps;
  /* an OP_MIX's source's last writer (1 + it), when only its source makes
   * it wait for that op: a silent mix needn't (p2) */
  uint32_t *mix_src;
  /* the ops as tasks (p2: a run of ops, each waiting only for the one
   * before, the only one waiting for that): task t's ops task_ops
   * [task_at[t] .. task_at[t + 1]], its waits, who waits for it
   * (touts[tout_at[t] ..]), and when an edge needn't be waited: the
   * mix (1 + its op) whose silence frees it, 0 never; its priority, the
   * longest path from it (a device 8, another op 1) */
  uint32_t n_tasks;
  uint32_t *task_at, *task_ops, *tdeps, *tout_at, *touts, *drop_op, *tprio;
  /* a pool's run of a process (daw_plan_pool): each task's waits left,
   * the ready ones' queue (gen << 32 | task), the edges this process
   * frees, the threads' scratch */
  DAW_POOL *pool;
  _Atomic uint32_t *left;
  _Atomic uint64_t *slots;
  uint8_t *freed;
  _Atomic uint32_t head, tail, done;
  uint32_t gen;
  SCRATCH *scratch;
  unsigned n_scratch;
  /* the instances that run elsewhere (their type's start: p4) -- the
   * ops on tasks then, one thread too -- and each thread's parked tasks:
   * parks[thread * n_async ..], n_park[thread] of them */
  uint32_t n_async;
  PARK *parks;
  uint32_t *n_park;
  /* with them, a thread with nothing to take sleeps on the bell (rung by
   * a push and the last task's end) instead of spinning: the helpers
   * want the cores, and a realtime thread spinning RLIMIT_RTTIME's 200
   * ms is killed */
  _Atomic uint32_t bell, idlers;
  /* each thread's time in tasks, the last job (its own slot), and what
   * the processes on the pool took since daw_plan_cost: their wall time
   * on the caller, the threads' summed work -- the engine's one-thread
   * estimate (p3) */
  uint64_t *busy;
  uint64_t cost_wall, cost_work;
  uint32_t run_frames;
  const DAW_TRANSPORT *run_tr;
  INST *inst;
  size_t n_inst, cap_inst;
  TARGET *targets; /* by track */
  size_t n_targets, cap_targets;
  /* the MIDI effects (d11), each after the one it hears, run first each
   * process; what one gives, before it's handed on (NOTE_QUEUE) */
  TARGET *nodes;
  size_t n_nodes, cap_nodes;
  /* more ways into a node than its own (d11b: a MIDI Effect Rack's
   * chains into its merge) */
  TARGET *links;
  size_t n_links, cap_links;
  DAW_NOTE_AT *node_out;
  /* what the MIDI Outs sent this process (m4a), in the order sent, and
   * a node's own block's before it's put there (DAW_PLAN_MIDI_OUT) */
  DAW_PLAN_MIDI *mout;
  size_t n_mout;
  DAW_MIDI_OUT_AT *mout_node;
  int key_root, key_scale; /* the song's key, in the transport */
  float sleep;             /* daw_plan_sleep's threshold, linear; 0 off */
  /* the instruments a MIDI effect gone since prev fed (the notes it held
   * would never end): stopped at daw_plan_start, instances by index */
  uint32_t *panic;
  size_t n_panic;
  float *bufs; /* n_bufs of DAW_MAX_BLOCK stereo frames */
  uint32_t n_bufs;
  uint32_t master;  /* the buffer the master ends in */
  uint32_t discard; /* unrouted outputs' (BUF_NONE: none needed) */
  PENDING *pending;
  size_t n_pending, cap_pending;
  float *meters; /* n_meters * DAW_METER_VALUES */
  size_t n_meters;
  size_t n_kept;
  uint32_t *by_id; /* the instances' indices, by device id */
  DAW_NOTE_AT *note_q;
  DAW_CTL_AT *ctl_q;
  DAW_PARAM_AT *param_q;
  uint32_t dropped; /* events a full queue refused */
  RACK *racks;      /* by id */
  size_t n_racks;
  MAP *maps;
  size_t n_maps;
  LEARN *learn;
  size_t n_learn;
  WORK *work;  /* n_maps + 1: every macro's fan-out at once fits */
  MODT *modts; /* d13 */
  size_t n_modts;
  MODR *modr;
  size_t n_modr;
  /* what the screen reads (d13, the knobs' live dots): each modt's sent,
   * then each rack's modulators' value and phase (0..1 of a turn), as
   * float bits -- written once a process, read from any thread */
  _Atomic uint32_t *shown;
  MOD_CLOCK *clock; /* NULL: nothing modulated */
  EAR *ears;
  size_t n_ears, cap_ears;
  uint32_t clock_from;
  int clock_borrowed, clock_given, clock_kept;
  AUDIO *audio;
  size_t n_audio, cap_audio;
  GAIN *gains;
  size_t n_gains, cap_gains;
  HEARD *heard; /* by track */
  size_t n_heard;
  CHAIN_HEARD *chains; /* a rack's together */
  size_t n_chains, cap_chains;
  /* the stems the next process writes (d5d): a buffer per track (its
   * index), NULL none */
  float *const *stems;
  size_t n_stems;
  int stems_raw; /* before the fader, heard or not (a freeze's: d9e) */
  DELAY *delays; /* delay compensation's (d9b) */
  size_t n_delays, cap_delays;
  int64_t latency; /* the master's, against the timeline */
  /* the realtime side's: an instance's latency moved since the build
   * (d9c) -- the plan's delays no longer fit it */
  _Atomic uint32_t moved;
  float *stem_buf; /* a delayed stem's frames: DAW_MAX_BLOCK * 2 */
  AUTO *autos;     /* the automation lanes (d5c) */
  size_t n_autos, cap_autos;
  /* the mixer lanes' moves this process (cap: a move a control period
   * each, and one at the start), and the frame the next process starts
   * at when it follows on (a jump reads the lanes at its start too) */
  GAIN_EV *gev;
  size_t n_gev, cap_gev;
  int64_t auto_next;
  float *ramps;
  float *ramp2; /* two gliding gains' products: DAW_MAX_BLOCK * 2 */
  /* the inputs' frames for the next process (daw_plan_inputs), and each
   * track's input peaks (left, right) since the last reset */
  const float *in[DAW_PLAN_INPUTS];
  float *in_meters;
  size_t n_in_meters;
  /* playing ahead (plan_ahead.c; notes/daw-threads.md "a"):
   * an ahead plan's slots -- by slot, its track (index), its buffer
   * (each one's chain output, copied where its sends would read it) and
   * that buffer's latency; by track, its slot (-1 none) -- and a live
   * plan's slots taken, the frames daw_plan_takes gave (n_take, by the
   * ahead plan's slot) */
  uint32_t *slot_track, *slot_buf, *slot_id; /* slot_id: the track's id */
  int64_t *slot_lat;
  size_t n_slots;
  int32_t *slot_of;
  const float **take;
  size_t n_take;
  /* a live plan's ahead plan (not its own: whoever built both frees
   * both), what the UI side's lookups by device or instance look in too:
   * every instance is in one of the two */
  DAW_PLAN *with;
#ifdef DAW_PROFILE
  /* profile.h's: the steps' and ops' time; the last run()'s (a band
   * split's instance runs inside its op: not counted twice) */
  DAW_PROF_COUNT prof[DAW_PROF_PHASES];
  uint64_t prof_inner;
  /* each op's time this process, the steps' before them, and who's told
   * at its end (daw_plan_profile_hook) */
  uint64_t *prof_op, prof_serial;
  DAW_PLAN_PROF_HOOK hook;
  void *hook_user;
#endif
};

/* a route: the chain of track `owner` (-1 the master) reads track `src` */
typedef struct {
  int owner, src;
} USE;

/* the builder's state: the project, the plan (its buffers: every one
 * taken a new one, so ops on other threads never share one:
 * notes/daw-threads.md p1), the first error */
typedef struct {
  const DAW_PROJECT *p;
  DAW_PLAN *pl;
  int failed;
  char *err;
  size_t errlen;
  DAW_PLAN *prev;
  /* the previous song's other plan (playing ahead: a track moving
   * between the two takes its instances, players, delays and racks'
   * modulators from there -- prev first, it after); NULL none */
  DAW_PLAN *other;
  const struct DAW_HOST *host;
  int live; /* the engine's: Reduced Latency When Monitoring applies */
  /* playing ahead (plan_ahead.c): the whole project, the ahead plan
   * (ahead[] by track: the tracks in it) or the live plan around one
   * (from: its slots) */
  enum { MODE_WHOLE, MODE_AHEAD, MODE_AROUND } mode;
  const uint8_t *ahead;
  const DAW_PLAN *from;
  uint32_t pads; /* chains numbered for the choke groups */
  /* sidechains, by track index: the taps devices read (1 << DAW_TAP_*),
   * the buffers holding them (BUF_NONE: none), whether the track's been
   * built ahead (0 no, 1 under way, 2 done); the routes as (the track
   * whose chain reads, the track read); the zero buffer unrouted inputs
   * read */
  uint8_t *tapped, *state;
  uint32_t *post_fx, *post_mix;
  USE *uses;
  size_t n_uses, cap_uses;
  uint32_t zero;
  /* the return tracks' inputs (d5b): a buffer each the whole process,
   * the sends summed into it; their tracks' first index */
  uint32_t ret_in[DAW_SENDS];
  int n_ret, first_ret;
} BUILD;

typedef struct {
  uint8_t key_lo, key_hi;
  float vel_lo, vel_hi;
  int play;                  /* the note played on inside, -1 as taken */
  uint32_t rack, choke, pad; /* TARGET's */
  uint32_t from;             /* TARGET's: whose notes come in */
} ZONE;

/* the functions shared between the plan's files */

/* plan_build.c: building the ops: the tree walked */
int daw_plan_grow(void *arr, size_t *cap, size_t count, size_t elem);
void daw_plan_fail(BUILD *build, const char *why);
void daw_plan_emit(BUILD *build, OP op);
int daw_plan_track_by_id(const DAW_PROJECT *project, uint32_t id);
INST *daw_plan_find(const DAW_PLAN *plan, uint32_t id);
void daw_plan_build_track(BUILD *build, int i, uint32_t buf);
void daw_plan_track_sends(BUILD *build, int i, uint32_t tb);
int daw_plan_queues(DAW_PLAN *plan);
void daw_plan_prebuild(BUILD *build, int s);
void daw_plan_compensate(BUILD *build);
void daw_plan_automation(BUILD *build);
uint32_t daw_plan_chain_gain(BUILD *build, const DAW_DEVICE *rack, size_t idx,
                             uint32_t which, int pre, int heard);
void daw_plan_heard_work(DAW_PLAN *plan);
void daw_plan_chains_work(DAW_PLAN *plan, uint32_t rack, float sel);

/* plan_gains.c: the live gains (faders, sends, a rack's chains') and
 * what's heard */
int daw_plan_grow(void *arr, size_t *cap, size_t count, size_t elem);
void daw_plan_fail(BUILD *build, const char *why);
int daw_plan_track_by_id(const DAW_PROJECT *project, uint32_t id);
void daw_plan_gain_set(GAIN *gain, int jump);
GAIN *daw_plan_gain_find(const DAW_PLAN *plan, uint32_t track_id, uint32_t rack,
                         uint32_t chain, uint32_t which);
uint32_t daw_plan_gain_of(BUILD *build, uint32_t track_id, uint32_t which,
                          const DAW_MIXER *mixer, int pre);
uint32_t daw_plan_chain_gain(BUILD *build, const DAW_DEVICE *rack, size_t idx,
                             uint32_t which, int pre, int heard);
void daw_plan_heard_work(DAW_PLAN *plan);
void daw_plan_chains_work(DAW_PLAN *plan, uint32_t rack, float sel);
CHAIN_HEARD *daw_plan_chain_find(const DAW_PLAN *plan, uint32_t rack,
                                 uint32_t index);
void daw_plan_tracks_heard(DAW_PLAN *plan);
void daw_plan_chains_heard(DAW_PLAN *plan, uint32_t rack, float sel);

/* plan_latency.c: sidechains and delay compensation */
void daw_plan_fail(BUILD *build, const char *why);
void daw_plan_prebuild(BUILD *build, int s);
void daw_plan_build_track(BUILD *build, int i, uint32_t buf);
void daw_plan_track_sends(BUILD *build, int i, uint32_t tb);
void daw_plan_emit(BUILD *build, OP op);
int daw_plan_sidechains(BUILD *build);
void daw_plan_compensate(BUILD *build);

/* plan_ahead.c: playing ahead -- an ahead plan's slot for track's
 * output (its buffer copied into one of its own, 0 out of memory), and
 * in a live plan around it, track's output taken from its slot (an
 * ahead group's children's too, for their sends), its buffer */
int daw_plan_slot_add(BUILD *build, int track, uint32_t buf);
uint32_t daw_plan_take_track(BUILD *build, int track);
void daw_plan_build_track(BUILD *build, int i, uint32_t buf);
void daw_plan_track_sends(BUILD *build, int i, uint32_t tb);

/* plan_control.c: macros, learned controllers, modulators, automation:
 * compiled, and moved live */
RACK *daw_plan_find_rack(const DAW_PLAN *plan, uint32_t id);
int daw_plan_controls(const DAW_PROJECT *project, DAW_PLAN *plan,
                      DAW_PLAN *prev, DAW_PLAN *other);
void daw_plan_automation(BUILD *build);
void daw_plan_fail(BUILD *build, const char *why);
void daw_plan_put_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset);
void daw_plan_set_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset);
void daw_plan_rack_move(DAW_PLAN *plan, uint32_t rack, uint32_t index,
                        float value, uint32_t offset, int modulated);
void daw_plan_chains_heard(DAW_PLAN *plan, uint32_t rack, float sel);
int daw_plan_param_at(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                      float value, uint32_t offset);
void daw_plan_queue_param(DAW_PLAN *plan, INST *in, uint32_t index,
                          float value);

/* plan_deps.c: the ops' dependencies and tasks (notes/daw-threads.md p0-p2) */
void daw_plan_scratch_free(DAW_PLAN *plan);
void daw_plan_tasks_free(DAW_PLAN *plan);
int daw_plan_deps(DAW_PLAN *plan);

/* plan.c: the plan's life: freed, started; notes, meters, the mixer's calls */
void daw_plan_tasks_free(DAW_PLAN *plan);
void daw_plan_scratch_free(DAW_PLAN *plan);
void daw_plan_queue_param(DAW_PLAN *plan, INST *in, uint32_t index,
                          float value);
void daw_plan_set_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset);
void daw_plan_meter(float *meter, const float *src, size_t count, float gain_l,
                    float gain_r);
int daw_plan_audio_input(DAW_PLAN *plan, const AUDIO *audio, float *dst,
                         uint32_t frames, const DAW_TRANSPORT *transport);
void daw_plan_deliver(DAW_PLAN *plan, size_t track, uint32_t from,
                      uint32_t offset, const DAW_NOTE_EVENT *event);
void daw_plan_gain_set(GAIN *gain, int jump);
void daw_plan_tracks_heard(DAW_PLAN *plan);
void daw_plan_chains_heard(DAW_PLAN *plan, uint32_t rack, float sel);

/* plan_process.c: a block: automation and modulators ticked, gains glided, the
 * ops run (one thread or the pool) */
void daw_plan_deliver(DAW_PLAN *plan, size_t track, uint32_t from,
                      uint32_t offset, const DAW_NOTE_EVENT *event);
int daw_plan_param_at(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                      float value, uint32_t offset);
void daw_plan_rack_move(DAW_PLAN *plan, uint32_t rack, uint32_t index,
                        float value, uint32_t offset, int modulated);
void daw_plan_put_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset);
void daw_plan_gain_set(GAIN *gain, int jump);
void daw_plan_meter(float *meter, const float *src, size_t count, float gain_l,
                    float gain_r);
int daw_plan_audio_input(DAW_PLAN *plan, const AUDIO *audio, float *dst,
                         uint32_t frames, const DAW_TRANSPORT *transport);

#endif
