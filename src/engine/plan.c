#include "plan.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "analysis/analyze.h"
#include "automation.h"
#include "bands.h"
#include "clips.h"
#include "control.h"
#include "convolver.h"
#include "fx.h"
#include "fx/gain.h"
#include "midifx.h"
#include "modulator.h"
#include "pool.h"
#include "profile.h"
#include "sampler_device.h"
#include "stream.h"
#include "synth/smooth.h"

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
} OP_KIND;

/* a float as bits and back: the screen's atomics (d13) */
static uint32_t bits_of(float f) {
  uint32_t u;
  memcpy(&u, &f, sizeof u);
  return u;
}

static float float_of(uint32_t u) {
  float f;
  memcpy(&f, &u, sizeof f);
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
  uint32_t from; /* borrowed: its index in prev */
  int borrowed, given;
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

static uint64_t key(uint32_t kind, uint32_t id, uint32_t a, uint32_t b) {
  return (uint64_t)kind << 60 | (uint64_t)id << 24 |
         (uint64_t)(a & 0xffffu) << 8 | (b & 0xffu);
}

static uint32_t key_id(uint64_t k) { return (uint32_t)(k >> 24); }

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
  size_t n;
  float last;
  int given;
} AUTO;

/* an instance's events for its next process(): VST3's IEventList and
 * IParameterChanges, filled on the realtime thread */
#define NOTE_QUEUE 128
#define PARAM_QUEUE_MIN 64

typedef struct {
  const DAW_DEVICE_TYPE *type;
  void *st;
  DAW_NOTE_AT *notes;   /* NOTE_QUEUE */
  DAW_PARAM_AT *params; /* param_cap */
  uint32_t n_notes, n_params, param_cap;
  uint32_t id;      /* the device's */
  const void *data; /* the device's (a sample, a keymap) */
  float *shadow;    /* what the instance was given last (the UI's copy) */
  float *live;      /* what it was last told (the realtime side's copy) */
  uint32_t from;    /* borrowed: its index in prev */
  int borrowed;     /* while building: still prev's */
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
  uint32_t from; /* borrowed: its index in prev */
  int borrowed, given;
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
  float live[DAW_RACK_ALL];
  float now[DAW_RACK_ALL];
  uint32_t map0, n_maps;
  uint32_t depth; /* racks around it */
  uint32_t *modt; /* DAW_RACK_ALL: INST's */
  DAW_MODS *mods; /* NULL: no routes, nothing ticks */
  uint32_t from;  /* borrowed: its index in prev */
  int borrowed, given;
  /* the notes its ear heard (d13b), for the ticks at or after their
   * offsets (NOTE_QUEUE; NULL: no ear) */
  DAW_NOTE_AT *heard;
  uint32_t n_heard;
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
  /* what op i waits for on other threads (ctui-wm's notes/daw-threads.md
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
  int clock_borrowed, clock_given;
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
 * taken a new one, so ops on other threads never share one: ctui-wm's
 * notes/daw-threads.md p1), the first error */
typedef struct {
  const DAW_PROJECT *p;
  DAW_PLAN *pl;
  int failed;
  char *err;
  size_t errlen;
  DAW_PLAN *prev;
  const struct DAW_HOST *host;
  int live;      /* the engine's: Reduced Latency When Monitoring applies */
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

static int grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 16;
  void *p = realloc(*(void **)arr, c * elem);
  if (!p) {
    return 0;
  }
  *(void **)arr = p;
  *cap = c;
  return 1;
}

static void fail(BUILD *b, const char *why) {
  if (!b->failed && b->errlen) {
    snprintf(b->err, b->errlen, "%s", why);
  }
  b->failed = 1;
}

static void emit(BUILD *b, OP op) {
  DAW_PLAN *pl = b->pl;
  if (!grow(&pl->ops, &pl->cap_ops, pl->n_ops, sizeof(OP))) {
    fail(b, "out of memory");
    return;
  }
  pl->ops[pl->n_ops++] = op;
}

static uint32_t buf_take(BUILD *b) { return b->pl->n_bufs++; }

static void pan_gains(float volume, float pan, float *gl, float *gr) {
  udsp_pan_gains(pan, UDSP_PAN_BALANCE, gl, gr);
  *gl *= volume;
  *gr *= volume;
}

/* g's gains: its fader's or its send's, times whether it's heard */
static void gain_target(const GAIN *g, float *gl, float *gr) {
  if (g->which) {
    *gl = *gr = g->level;
  } else {
    pan_gains(g->volume, g->pan, gl, gr);
  }
  if (g->follows) {
    *gl *= g->on;
    *gr *= g->on;
  }
}

/* g gliding to its gains (jump: there at once) */
static void gain_set(GAIN *g, int jump) {
  float gl, gr;
  gain_target(g, &gl, &gr);
  if (jump) {
    udsp_smooth_init(&g->l, gl, g->l.frames);
    udsp_smooth_init(&g->r, gr, g->r.frames);
  } else {
    udsp_smooth_to(&g->l, gl);
    udsp_smooth_to(&g->r, gr);
  }
}

/* g heard or not, gliding there */
static void gain_on(GAIN *g, int on) {
  const float v = on ? 1.0f : 0.0f;
  if (g->follows && g->on != v) {
    g->on = v;
    gain_set(g, 0);
  }
}

static GAIN *gain_find(const DAW_PLAN *pl, uint32_t track_id, uint32_t rack,
                       uint32_t chain, uint32_t which) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (g->track_id == track_id && g->rack == rack && g->chain == chain &&
        g->which == which) {
      return g;
    }
  }
  return NULL;
}

/* the live gain keyed as `like` (its track, its follows): 1 + its index
 * (OP.gain), made the first time from m, heard or not */
static uint32_t gain_make(BUILD *b, GAIN like, const DAW_MIXER *m, int heard) {
  DAW_PLAN *pl = b->pl;
  GAIN *g = gain_find(pl, like.track_id, like.rack, like.chain, like.which);
  if (g) {
    return 1 + (uint32_t)(g - pl->gains);
  }
  if (!grow(&pl->gains, &pl->cap_gains, pl->n_gains, sizeof(GAIN))) {
    fail(b, "out of memory");
    return 0;
  }
  const uint32_t glide = b->p->rate * GLIDE_MS / 1000;
  g = &pl->gains[pl->n_gains];
  *g = like;
  g->volume = m->volume;
  g->pan = m->pan;
  g->level = like.which ? m->send[like.which - 1] : 0.0f;
  g->on = heard ? 1.0f : 0.0f;
  udsp_smooth_init(&g->l, 0.0f, glide);
  udsp_smooth_init(&g->r, 0.0f, glide);
  gain_set(g, 1);
  return 1 + (uint32_t)pl->n_gains++;
}

static int track_by_id(const DAW_PROJECT *p, uint32_t id);

/* track_id's live gains (0: the master's) -- its fader's (which 0, from
 * m's volume and pan), or its send k's (which 1 + k; pre: taken before
 * the fader, so heard or not on its own) */
static uint32_t gain_of(BUILD *b, uint32_t track_id, uint32_t which,
                        const DAW_MIXER *m, int pre) {
  const int t = track_by_id(b->p, track_id);
  return gain_make(b,
                   (GAIN){.track_id = track_id,
                          .which = which,
                          .track = t,
                          .follows = t >= 0 && (!which || pre)},
                   m, t < 0 || b->pl->heard[t].on);
}

/* rack's chain k's (daw_rack_inner's) fader or send, as gain_of */
static uint32_t chain_gain(BUILD *b, const DAW_DEVICE *rack, size_t k,
                           uint32_t which, int pre, int heard) {
  return gain_make(b,
                   (GAIN){.rack = rack->id,
                          .chain = (uint32_t)k,
                          .which = which,
                          .track = -1,
                          .follows = !which || pre},
                   &daw_rack_inner(rack, k)->mixer, heard);
}

/* --- what's heard (d9a) ----------------------------------------------------
 * Ableton's rules: a muted track never; a soloed one, what's inside it
 * and the groups it's in; a return unless soloed while others are (a
 * solo leaves the returns playing); everything while nothing's soloed.
 * Children come after their group, so one pass up and one down. */

static void heard_work(DAW_PLAN *pl) {
  HEARD *h = pl->heard;
  int solo_any = 0;
  for (size_t i = 0; i < pl->n_heard; i++) {
    h[i].below = h[i].solo;
    solo_any |= h[i].solo;
  }
  for (size_t i = pl->n_heard; i-- > 0;) {
    if (h[i].parent >= 0) {
      h[h[i].parent].below |= h[i].below;
    }
  }
  for (size_t i = 0; i < pl->n_heard; i++) {
    const int p = h[i].parent;
    h[i].above = p >= 0 && (h[p].solo || h[p].above);
    h[i].on = !h[i].mute && ((h[i].ret && !h[i].solo) || !solo_any ||
                             h[i].below || h[i].above);
  }
}

/* a rack's chains: unmuted, soloed if any is, answering the selector; its
 * returns unmuted */
static void chains_work(DAW_PLAN *pl, uint32_t rack, float sel) {
  int solo = 0;
  for (size_t i = 0; i < pl->n_chains; i++) {
    const CHAIN_HEARD *c = &pl->chains[i];
    solo |= c->rack == rack && !c->ret && c->solo;
  }
  for (size_t i = 0; i < pl->n_chains; i++) {
    CHAIN_HEARD *c = &pl->chains[i];
    if (c->rack == rack) {
      c->on = !c->mute && (c->ret || ((!solo || c->solo) && sel >= c->sel_lo &&
                                      sel <= c->sel_hi));
    }
  }
}

static CHAIN_HEARD *chain_find(const DAW_PLAN *pl, uint32_t rack,
                               uint32_t index) {
  for (size_t i = 0; i < pl->n_chains; i++) {
    if (pl->chains[i].rack == rack && pl->chains[i].index == index) {
      return &pl->chains[i];
    }
  }
  return NULL;
}

/* realtime: the heard worked out again, the gains following */
static void tracks_heard(DAW_PLAN *pl) {
  heard_work(pl);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (!g->rack && g->track >= 0) {
      gain_on(g, pl->heard[g->track].on);
    }
  }
}

static void chains_heard(DAW_PLAN *pl, uint32_t rack, float sel) {
  chains_work(pl, rack, sel);
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    const CHAIN_HEARD *c =
        g->rack == rack ? chain_find(pl, rack, g->chain) : NULL;
    if (c) {
      gain_on(g, c->on);
    }
  }
}

static const DAW_PLAN *sort_plan; /* qsort's: the build is the UI's */

static int by_id(const void *a, const void *b) {
  uint32_t x = sort_plan->inst[*(const uint32_t *)a].id;
  uint32_t y = sort_plan->inst[*(const uint32_t *)b].id;
  return x < y ? -1 : x > y;
}

/* the instance of a device (its id) in a plan, or NULL: a binary search,
 * realtime-safe */
static INST *find(const DAW_PLAN *pl, uint32_t id) {
  if (!pl->by_id) {
    return NULL;
  }
  size_t lo = 0, hi = pl->n_inst;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (pl->inst[pl->by_id[mid]].id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  if (lo == pl->n_inst || pl->inst[pl->by_id[lo]].id != id) {
    return NULL;
  }
  return &pl->inst[pl->by_id[lo]];
}

/* what an instance of d is given of its data: nothing while it's a
 * placeholder the loader still reads (u1c: a sampler's keymap, a
 * convolver's response) -- filled in place, then a new instance */
static const void *data_of(const DAW_DEVICE *d) {
  if (d->data && d->type == &daw_sampler_type &&
      ((const DAW_KEYMAP *)d->data)->loading) {
    return NULL;
  }
  if (d->data && d->type == &daw_convolver_type &&
      ((const DAW_SAMPLE *)d->data)->loading) {
    return NULL;
  }
  return d->data;
}

/* prev's instance of d, if it can carry on as d's: the same type and
 * sample, not taken by another plan */
static INST *prev_inst(BUILD *b, const DAW_DEVICE *d) {
  INST *in = b->prev ? find(b->prev, d->id) : NULL;
  if (!in || in->type != d->type || in->data != data_of(d) || in->given) {
    return NULL;
  }
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if ((d->type->params[i].flags & DAW_PARAM_REBUILD) &&
        in->shadow[i] != d->params[i]) {
      return NULL;
    }
  }
  return in;
}

static int pending(BUILD *b, uint32_t inst, uint32_t param, float v) {
  DAW_PLAN *pl = b->pl;
  if (!grow(&pl->pending, &pl->cap_pending, pl->n_pending, sizeof(PENDING))) {
    return 0;
  }
  pl->pending[pl->n_pending++] = (PENDING){inst, param, v};
  return 1;
}

static int track_by_id(const DAW_PROJECT *p, uint32_t id) {
  for (size_t i = 0; id && i < p->n_tracks; i++) {
    if (p->tracks[i]->id == id) {
      return (int)i;
    }
  }
  return -1;
}

/* the buffers an instance's buses read and write: the main ones in
 * place, a routed aux input its source's tap, the rest the zero buffer
 * (inputs) or the discard one (outputs) */
static void buses(BUILD *b, INST *in, const DAW_DEVICE *d) {
  uint32_t ni, no;
  const DAW_BUS_INFO *bi = daw_device_inputs(d->type, &ni);
  const DAW_BUS_INFO *bo = daw_device_outputs(d->type, &no);
  if (ni > DAW_MAX_BUSES || no > DAW_MAX_BUSES) {
    fail(b, "a device declares too many buses");
    return;
  }
  in->n_in = ni;
  in->n_out = no;
  for (uint32_t i = 0; i < ni; i++) {
    if (bi[i].channels != 2) {
      fail(b, "a device's bus isn't stereo");
      return;
    }
    uint32_t buf = b->zero;
    if (bi[i].type == DAW_BUS_MAIN) {
      buf = BUF_MAIN;
    } else {
      const DAW_ROUTE *r = &d->input[i];
      int t = track_by_id(b->p, r->track);
      if (t >= 0) {
        buf = r->tap == DAW_TAP_POST_MIXER ? b->post_mix[t] : b->post_fx[t];
      }
    }
    in->in_buf[i] = buf;
    in->in[i] = (DAW_BUS){NULL, 2, buf != b->zero, 0};
  }
  for (uint32_t i = 0; i < no; i++) {
    if (bo[i].channels != 2) {
      fail(b, "a device's bus isn't stereo");
      return;
    }
    in->out[i] = (DAW_BUS){NULL, 2, i == 0, 0};
  }
}

static uint32_t instantiate(BUILD *b, const DAW_DEVICE *d) {
  DAW_PLAN *pl = b->pl;
  const DAW_DEVICE_TYPE *t = d->type;
  const uint32_t idx = (uint32_t)pl->n_inst;
  INST *old = prev_inst(b, d);
  const void *data = data_of(d);
  const DAW_SETUP setup = {b->p->rate, DAW_MAX_BLOCK, b->host,
                           t,          data,          d->params};
  float *params = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  float *live = malloc((t->n_params ? t->n_params : 1) * sizeof(float));
  void *st = old ? old->st : calloc(1, t->size(&setup));
  if (!params || !live || !st ||
      !grow(&pl->inst, &pl->cap_inst, pl->n_inst, sizeof(INST))) {
    free(params);
    free(live);
    if (!old) {
      free(st);
    }
    fail(b, "out of memory");
    return 0;
  }
  memcpy(params, d->params, t->n_params * sizeof(float));
  memcpy(live, d->params, t->n_params * sizeof(float));
  pl->inst[idx] = (INST){.type = t,
                         .st = st,
                         .id = d->id,
                         .data = data,
                         .shadow = params,
                         .live = live};
  pl->n_inst++;
  buses(b, &pl->inst[idx], d);
  if (old) {
    pl->inst[idx].borrowed = 1;
    pl->inst[idx].from = (uint32_t)(old - b->prev->inst);
    old->given = 1; /* for this build's other lookups; undone on failure */
    pl->n_kept++;
    pl->inst[idx].latency =
        atomic_load_explicit(&old->now, memory_order_relaxed);
    atomic_store_explicit(&pl->inst[idx].now, pl->inst[idx].latency,
                          memory_order_relaxed);
    for (uint32_t i = 0; i < t->n_params; i++) {
      if ((old->reached || old->shadow[i] != params[i]) &&
          !pending(b, idx, i, params[i])) {
        fail(b, "out of memory");
      }
    }
    return idx;
  }
  t->init(st, &setup, data);
  for (uint32_t i = 0; i < t->n_params; i++) {
    t->set_param(st, i, params[i]);
  }
  if (t->prepare) {
    t->prepare(st);
  }
  pl->inst[idx].latency = t->latency ? t->latency(st) : 0;
  atomic_store_explicit(&pl->inst[idx].now, pl->inst[idx].latency,
                        memory_order_relaxed);
  return idx;
}

/* a rack's chains and returns into the plan's heard, worked out: the
 * index of its first */
static size_t chains_add(BUILD *b, const DAW_DEVICE *d) {
  DAW_PLAN *pl = b->pl;
  const size_t first = pl->n_chains;
  for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
    if (!grow(&pl->chains, &pl->cap_chains, pl->n_chains,
              sizeof(CHAIN_HEARD))) {
      fail(b, "out of memory");
      return first;
    }
    const DAW_CHAIN *c = daw_rack_inner(d, k);
    pl->chains[pl->n_chains++] =
        (CHAIN_HEARD){.rack = d->id,
                      .index = (uint32_t)k,
                      .sel_lo = c->sel_lo,
                      .sel_hi = c->sel_hi,
                      .ret = k >= d->n_chains,
                      .mute = (uint8_t)!!c->mixer.mute,
                      .solo = (uint8_t)!!c->mixer.solo};
  }
  chains_work(pl, d->id, d->params[DAW_RACK_SELECTOR]);
  return first;
}

/* what reaches chain c of rack inside zone z: inside a pad that plays
 * another note, c's keys are matched against that note */
static ZONE zone_meet(BUILD *b, const DAW_DEVICE *rack, ZONE z,
                      const DAW_CHAIN *c) {
  if (z.play >= 0) {
    if (z.play < c->key_lo || z.play > c->key_hi) {
      z.key_lo = 1;
      z.key_hi = 0; /* nothing gets in */
    }
  } else {
    z.key_lo = c->key_lo > z.key_lo ? c->key_lo : z.key_lo;
    z.key_hi = c->key_hi < z.key_hi ? c->key_hi : z.key_hi;
  }
  z.vel_lo = c->vel_lo > z.vel_lo ? c->vel_lo : z.vel_lo;
  z.vel_hi = c->vel_hi < z.vel_hi ? c->vel_hi : z.vel_hi;
  if (c->play_note >= 0 && c->play_note <= 127) {
    z.play = c->play_note;
  }
  if (c->choke) {
    z.rack = rack->id;
    z.choke = c->choke;
    z.pad = ++b->pads;
  }
  return z;
}

static ZONE build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z);

/* an effect rack's band split (d10d): an instance of daw.bands, told the
 * rack's split points and how many bands */
static uint32_t bands_of(BUILD *b, const DAW_DEVICE *rack, size_t parts) {
  float v[DAW_BANDS_N + 1];
  for (uint32_t k = 0; k < DAW_BANDS_N; k++) {
    v[k] = rack->params[DAW_RACK_SPLIT(k)];
  }
  v[DAW_BANDS_N] = (float)parts;
  const DAW_DEVICE d = {
      .id = BANDS_ID(rack->id), .type = &daw_bands_type, .params = v};
  return instantiate(b, &d);
}

/* chain i's part of an effect rack's split into cb, from in (a copy of
 * what came in) */
static void split_in(BUILD *b, const DAW_DEVICE *d, size_t i, size_t parts,
                     uint32_t bands, uint32_t cb, uint32_t in) {
  const int mode = parts > 1 ? d->split : DAW_RACK_WHOLE;
  if (mode == DAW_RACK_WHOLE) {
    emit(b, (OP){.kind = OP_COPY, .dst = cb, .src = in});
  } else if (i >= parts) {
    emit(b, (OP){.kind = OP_CLEAR, .dst = cb}); /* no part of it */
  } else {
    emit(b, (OP){.kind = OP_SPLIT,
                 .dst = cb,
                 .src = in,
                 .inst = bands,
                 .split = (uint8_t)mode,
                 .part = (uint8_t)i});
  }
}

/* what chain i of a mid / side or left / right split gives back, as its
 * part: the side's right turned over, a side's own channel alone */
static void split_out(BUILD *b, const DAW_DEVICE *d, size_t i, size_t parts,
                      uint32_t cb) {
  if (parts < 2 || i >= parts) {
    return;
  }
  if (d->split == DAW_RACK_MID_SIDE && i == 1) {
    emit(b, (OP){.kind = OP_SCALE, .dst = cb, .gl = 1.0f, .gr = -1.0f});
  } else if (d->split == DAW_RACK_LEFT_RIGHT) {
    emit(b, (OP){.kind = OP_SCALE,
                 .dst = cb,
                 .gl = i == 0 ? 1.0f : 0.0f,
                 .gr = i == 0 ? 0.0f : 1.0f});
  }
}

/* whether a rack's modulators hear notes: an envelope, a retrigger */
static int hears(const DAW_DEVICE *d) {
  for (int k = 0; k < DAW_RACK_MODS && d->type->n_params >= DAW_RACK_ALL;
       k++) {
    const int kind = (int)d->params[DAW_RACK_MOD(k, DAW_MOD_KIND)];
    if (kind == DAW_MOD_ENV ||
        ((kind == DAW_MOD_LFO || kind == DAW_MOD_RANDOM) &&
         d->params[DAW_RACK_MOD(k, DAW_MOD_RETRIG)] >= 0.5f)) {
      return 1;
    }
  }
  return 0;
}

/* rack d's ear (d13b): the notes reaching it on track (z: whose, through
 * which zones) -- an effect rack's from another track when it names one
 * (a MIDI sidechain) */
static void ear(BUILD *b, const DAW_DEVICE *d, uint32_t track, ZONE z) {
  DAW_PLAN *pl = b->pl;
  if (!hears(d)) {
    return;
  }
  EAR e = {.track = track,
           .from = z.from,
           .key_lo = z.key_lo,
           .key_hi = z.key_hi,
           .vel_lo = z.vel_lo,
           .vel_hi = z.vel_hi,
           .rack_id = d->id,
           .rack = -1};
  const int side = !strcmp(d->type->id, DAW_EFFECT_RACK) && d->notes_from
                       ? track_by_id(b->p, d->notes_from)
                       : -1;
  if (side >= 0) {
    e = (EAR){.track = (uint32_t)side,
              .key_hi = 127,
              .vel_hi = 1.0f,
              .rack_id = d->id,
              .rack = -1};
  }
  if (!grow(&pl->ears, &pl->cap_ears, pl->n_ears, sizeof(EAR))) {
    fail(b, "out of memory");
    return;
  }
  pl->ears[pl->n_ears++] = e;
}

static void build_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                       uint32_t track, ZONE z) {
  const int instrument = strcmp(d->type->id, DAW_INSTRUMENT_RACK) == 0 ||
                         strcmp(d->type->id, DAW_DRUM_RACK) == 0;
  ear(b, d, track, z);
  /* an effect rack's chains each take a copy of what came in */
  uint32_t in = 0, bands = 0;
  const size_t parts = instrument ? 0 : daw_rack_parts(d);
  if (!instrument) {
    in = buf_take(b);
    emit(b, (OP){.kind = OP_COPY, .dst = in, .src = buf});
    if (d->split == DAW_RACK_BANDS && parts > 1) {
      bands = bands_of(b, d, parts);
    }
  }
  emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  /* its returns' inputs (a drum rack's, d5b), its chains' sends summed */
  uint32_t rin[DAW_SENDS];
  const size_t n_ret = d->n_returns < DAW_SENDS ? d->n_returns : DAW_SENDS;
  for (size_t k = 0; k < n_ret; k++) {
    rin[k] = buf_take(b);
    emit(b, (OP){.kind = OP_CLEAR, .dst = rin[k]});
  }
  /* every chain heard or not (d9a): what isn't is at gain 0, its tail
   * ringing on behind it */
  const size_t heard = chains_add(b, d);
  for (size_t i = 0; i < d->n_chains && !b->failed; i++) {
    const DAW_CHAIN *c = d->chains[i];
    const int on = b->pl->chains[heard + i].on;
    uint32_t cb = buf_take(b);
    if (instrument) {
      emit(b, (OP){.kind = OP_CLEAR, .dst = cb});
    } else {
      split_in(b, d, i, parts, bands, cb, in);
    }
    build_chain(b, c, cb, track, zone_meet(b, d, z, c));
    if (!instrument) {
      split_out(b, d, i, parts, cb);
    }
    const uint32_t fader = chain_gain(b, d, i, 0, 0, on);
    for (size_t k = 0; k < n_ret; k++) {
      const int pre = d->returns[k]->pre;
      emit(b, (OP){.kind = OP_MIX,
                   .dst = rin[k],
                   .src = cb,
                   .gain = chain_gain(b, d, i, 1 + (uint32_t)k, pre, on),
                   .gain2 = pre ? 0 : fader,
                   .key = key(K_CHAIN_SEND, d->id, (uint32_t)i, (uint32_t)k)});
    }
    emit(b, (OP){.kind = OP_MIX,
                 .dst = buf,
                 .src = cb,
                 .gain = fader,
                 .key = key(K_CHAIN, d->id, (uint32_t)i, 0)});
  }
  /* the returns after every chain, into the rack's output */
  for (size_t k = 0; k < n_ret && !b->failed; k++) {
    const DAW_CHAIN *r = d->returns[k];
    build_chain(b, r, rin[k], track, z);
    const size_t at = d->n_chains + k;
    emit(b,
         (OP){.kind = OP_MIX,
              .dst = buf,
              .src = rin[k],
              .gain = chain_gain(b, d, at, 0, 0, b->pl->chains[heard + at].on),
              .key = key(K_CHAIN, d->id, (uint32_t)at, 0)});
  }
}

static TARGET target_of(BUILD *b, uint32_t track, uint32_t inst, ZONE z) {
  return (TARGET){.track = track,
                  .inst = inst,
                  .key_lo = z.key_lo,
                  .key_hi = z.key_hi,
                  .vel_lo = z.vel_lo,
                  .vel_hi = z.vel_hi,
                  .play = z.play,
                  .rack = z.rack,
                  .choke = z.choke,
                  .pad = z.pad,
                  .from = z.from,
                  .track_id =
                      track < b->p->n_tracks ? b->p->tracks[track]->id : 0};
}

/* what follows a MIDI effect node: every note it gives, the zones still to
 * come only */
static ZONE after_node(const DAW_PLAN *pl, ZONE z) {
  return (ZONE){.key_hi = 127,
                .vel_hi = 1.0f,
                .play = -1,
                .rack = z.rack,
                .choke = z.choke,
                .pad = z.pad,
                .from = (uint32_t)pl->n_nodes};
}

static int put_target(BUILD *b, TARGET **arr, size_t *n, size_t *cap,
                      TARGET t) {
  if (!grow(arr, cap, *n, sizeof(TARGET))) {
    fail(b, "out of memory");
    return 0;
  }
  (*arr)[(*n)++] = t;
  return 1;
}

/* a MIDI Effect Rack (d11b): each chain's MIDI effects after its zones,
 * what every chain gives -- an empty one what it takes -- into a merge
 * that what follows the rack hears; a chain not heard (muted, another
 * soloed, the selector) lets no note on out, its offs still */
static ZONE build_midi_rack(BUILD *b, const DAW_DEVICE *d, uint32_t buf,
                            uint32_t track, ZONE z) {
  DAW_PLAN *pl = b->pl;
  ear(b, d, track, z);
  float none = 0.0f;
  const DAW_DEVICE m = {
      .id = MERGE_ID(d->id), .type = &daw_notes_type, .params = &none};
  const uint32_t merge = instantiate(b, &m);
  const size_t heard = chains_add(b, d);
  for (size_t i = 0; i < d->n_chains && !b->failed; i++) {
    const DAW_CHAIN *c = d->chains[i];
    TARGET t = target_of(b, track, merge,
                         build_chain(b, c, buf, track, zone_meet(b, d, z, c)));
    t.gate = (uint32_t)(heard + i) + 1;
    put_target(b, &pl->links, &pl->n_links, &pl->cap_links, t);
  }
  TARGET t = target_of(b, track, merge, z);
  t.from = UINT32_MAX; /* only its links reach it */
  put_target(b, &pl->nodes, &pl->n_nodes, &pl->cap_nodes, t);
  return after_node(pl, z);
}

static ZONE build_chain(BUILD *b, const DAW_CHAIN *c, uint32_t buf,
                        uint32_t track, ZONE z) {
  for (size_t i = 0; i < c->n_devices && !b->failed; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->bypass) {
      continue;
    }
    if (!strcmp(d->type->id, DAW_MIDI_RACK)) {
      z = build_midi_rack(b, d, buf, track, z);
      continue;
    }
    if (d->type->role == DAW_ROLE_RACK) {
      build_rack(b, d, buf, track, z);
      continue;
    }
    uint32_t inst = instantiate(b, d);
    if (b->failed) {
      return z;
    }
    DAW_PLAN *pl = b->pl;
    const TARGET t = target_of(b, track, inst, z);
    if (d->type->role == DAW_ROLE_MIDI) {
      /* a MIDI effect (d11): no op, the stage runs it; what's after it
       * in the chain hears it, through the zones still to come only */
      if (!put_target(b, &pl->nodes, &pl->n_nodes, &pl->cap_nodes, t)) {
        return z;
      }
      z = after_node(pl, z);
      continue;
    }
    if (d->type->role == DAW_ROLE_INSTRUMENT &&
        !put_target(b, &pl->targets, &pl->n_targets, &pl->cap_targets, t)) {
      return z;
    }
    emit(b, (OP){.kind = OP_DEVICE,
                 .dst = buf,
                 .inst = inst,
                 .key = key(K_DEVICE, d->id, 0, 0)});
  }
  return z;
}

static const ZONE ALL = {0, 127, 0.0f, 1.0f, -1, 0, 0, 0, 0};

static void build_children(BUILD *b, int group, uint32_t buf);

/* an audio track's clips into buf, prev's player carrying on */
/* a frozen track's file (d9e) as its one region, from the song's first
 * frame, at its own speed */
static int frozen_region(const DAW_TRACK *t, DAW_AUDIO_REGION **out,
                         size_t *n) {
  *out = malloc(sizeof(DAW_AUDIO_REGION));
  *n = *out ? 1 : 0;
  if (*out) {
    **out = (DAW_AUDIO_REGION){.start = 0,
                               .end = t->frozen_frames,
                               .sample = t->frozen,
                               .step = DAW_CLIP_STEP_ONE,
                               .gain = 1.0f,
                               .clip_end = t->frozen_frames};
  }
  return *out != NULL;
}

static void build_audio(BUILD *b, int i, uint32_t buf) {
  DAW_PLAN *pl = b->pl;
  const DAW_TRACK *t = b->p->tracks[i];
  AUDIO a = {.track_id = t->id,
             .track = (uint32_t)i,
             .monitor = t->frozen ? DAW_MONITOR_OFF : t->monitor,
             .arm = t->arm && !t->frozen};
  for (int c = 0; c < 2; c++) {
    a.slot[c] = !t->frozen && t->input.source && t->slot[c] >= 0 &&
                        t->slot[c] < DAW_PLAN_INPUTS
                    ? t->slot[c]
                    : -1;
  }
  if (!(t->frozen ? frozen_region(t, &a.regions, &a.n)
                  : daw_clips_regions(
                        t, &b->p->tempo,
                        daw_tempo_map_frame(&b->p->tempo, b->p->length),
                        &a.regions, &a.n)) ||
      !grow(&pl->audio, &pl->cap_audio, pl->n_audio, sizeof(AUDIO))) {
    free(a.regions);
    fail(b, "out of memory");
    return;
  }
  for (size_t k = 0; b->prev && k < b->prev->n_audio && !a.st; k++) {
    AUDIO *o = &b->prev->audio[k];
    if (o->track_id == t->id && !o->given) {
      a.st = o->st;
      a.borrowed = 1;
      a.from = (uint32_t)k;
      o->given = 1; /* undone on failure */
    }
  }
  if (!a.st) {
    a.st = daw_clip_player_new(b->host ? b->host->streams : NULL);
    if (!a.st) {
      free(a.regions);
      fail(b, "out of memory");
      return;
    }
  }
  pl->audio[pl->n_audio] = a;
  emit(b, (OP){.kind = OP_AUDIO, .dst = buf, .inst = (uint32_t)pl->n_audio});
  pl->n_audio++;
}

/* track i's devices into buf: a group's children summed first, an audio
 * track's clips */
static void build_track(BUILD *b, int i, uint32_t buf) {
  const DAW_TRACK *t = b->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    build_children(b, i, buf);
  } else if (t->kind == DAW_TRACK_RETURN) {
    emit(b,
         (OP){.kind = OP_COPY, .dst = buf, .src = b->ret_in[i - b->first_ret]});
  } else if (t->kind == DAW_TRACK_AUDIO || t->frozen) {
    build_audio(b, i, buf);
  } else {
    emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  }
  if (!t->frozen) { /* frozen (d9e): its devices out, its file in */
    build_chain(b, &t->chain, buf, (uint32_t)i, ALL);
  }
}

/* track i's sends from tb (its devices' output) into the returns: before
 * its fader into a return that's pre, else through it too; a return's
 * only into those after it. Every one, off or not (d9a): one at 0 is
 * skipped while it stays there, and turned on it glides in. */
static void track_sends(BUILD *b, int i, uint32_t tb) {
  const DAW_TRACK *t = b->p->tracks[i];
  const int own = t->kind == DAW_TRACK_RETURN ? i - b->first_ret : -1;
  for (int k = own + 1; k < b->n_ret; k++) {
    const int pre = b->p->tracks[b->first_ret + k]->chain.pre;
    emit(b,
         (OP){.kind = OP_MIX,
              .dst = b->ret_in[k],
              .src = tb,
              .gain = gain_of(b, t->id, 1 + (uint32_t)k, &t->chain.mixer, pre),
              .gain2 = pre ? 0 : gain_of(b, t->id, 0, &t->chain.mixer, 0),
              .key = key(K_SEND, t->id, (uint32_t)k, 0)});
  }
}

/* the tracks inside group (-1: the master) summed into buf */
static void build_children(BUILD *b, int group, uint32_t buf) {
  const DAW_PROJECT *p = b->p;
  emit(b, (OP){.kind = OP_CLEAR, .dst = buf});
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent != group) {
      continue;
    }
    /* a sidechain's source was built ahead, into a buffer of its own */
    const int ahead = b->post_fx[i] != BUF_NONE;
    uint32_t tb = ahead ? b->post_fx[i] : buf_take(b);
    if (!ahead) {
      build_track(b, (int)i, tb);
      track_sends(b, (int)i, tb);
    }
    const uint32_t g = gain_of(b, t->id, 0, &t->chain.mixer, 0);
    emit(b,
         (OP){.kind = OP_METER, .src = tb, .inst = 1 + (uint32_t)i, .gain = g});
    emit(b, (OP){.kind = OP_STEM,
                 .src = tb,
                 .inst = (uint32_t)i,
                 .gain = g,
                 .key = key(K_STEM, t->id, 0, 0)});
    emit(b, (OP){.kind = OP_MIX,
                 .dst = buf,
                 .src = tb,
                 .gain = g,
                 .key = key(K_OUT, t->id, 0, 0)});
  }
}

/* --- sidechains -----------------------------------------------------------
 * A track a device reads through an aux input is built ahead of
 * everything, into a buffer of its own that lives the whole process
 * (Post FX; Post Mixer is a scaled copy), and where it sits in its
 * group the buffer is just summed in. Ahead means in dependency order:
 * before a track tapped by its own chain or its children's, before a
 * group whose child it is; a loop fails the build. */

/* t is s or inside it */
static int inside(const DAW_PROJECT *p, int t, int s) {
  for (; t >= 0; t = p->tracks[t]->parent) {
    if (t == s) {
      return 1;
    }
  }
  return 0;
}

static void collect(BUILD *b, const DAW_CHAIN *c, int owner) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      collect(b, daw_rack_inner(d, k), owner);
    }
    if (d->bypass) {
      continue;
    }
    uint32_t n;
    const DAW_BUS_INFO *bi = daw_device_inputs(d->type, &n);
    for (uint32_t k = 0; k < n && k < DAW_MAX_BUSES; k++) {
      if (bi[k].type != DAW_BUS_AUX) {
        continue;
      }
      b->zero = 0; /* wanted: numbered below */
      int src = track_by_id(b->p, d->input[k].track);
      if (src < 0 || b->p->tracks[src]->kind == DAW_TRACK_RETURN) {
        continue; /* a return can't key one: built after every send */
      }
      b->tapped[src] |= (uint8_t)(1u << d->input[k].tap);
      if (!grow(&b->uses, &b->cap_uses, b->n_uses, sizeof(USE))) {
        fail(b, "out of memory");
        return;
      }
      b->uses[b->n_uses++] = (USE){owner, src};
    }
  }
}

static void prebuild(BUILD *b, int s) {
  const DAW_PROJECT *p = b->p;
  if (b->state[s] == 2 || b->failed) {
    return;
  }
  if (b->state[s] == 1) {
    fail(b, "a sidechain loop: a track keys a device it feeds");
    return;
  }
  b->state[s] = 1;
  for (size_t u = 0; u < b->n_uses; u++) {
    if (inside(p, b->uses[u].owner, s)) {
      prebuild(b, b->uses[u].src);
    }
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    if (b->tapped[t] && (int)t != s && inside(p, (int)t, s)) {
      prebuild(b, (int)t);
    }
  }
  if (b->failed) {
    return;
  }
  build_track(b, s, b->post_fx[s]);
  track_sends(b, s, b->post_fx[s]);
  b->state[s] = 2;
  const uint32_t q = b->post_mix[s];
  if (q != BUF_NONE) {
    /* silent while it isn't heard: its fader's gain is 0 then */
    const DAW_TRACK *t = p->tracks[s];
    emit(b, (OP){.kind = OP_COPY, .dst = q, .src = b->post_fx[s]});
    emit(b, (OP){.kind = OP_SCALE,
                 .dst = q,
                 .gain = gain_of(b, t->id, 0, &t->chain.mixer, 0)});
  }
}

/* the routes found, their buffers numbered from 0 (the zero buffer, the
 * discard one, then each tap's), the stack's start after them */
static int sidechains(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  const size_t n = p->n_tracks ? p->n_tracks : 1;
  b->tapped = calloc(n, 1);
  b->state = calloc(n, 1);
  b->post_fx = malloc(n * sizeof(uint32_t));
  b->post_mix = malloc(n * sizeof(uint32_t));
  if (!b->tapped || !b->state || !b->post_fx || !b->post_mix) {
    fail(b, "out of memory");
    return 0;
  }
  b->zero = BUF_NONE;
  for (size_t i = 0; i < p->n_tracks; i++) {
    collect(b, &p->tracks[i]->chain, (int)i);
  }
  collect(b, &p->master, -1);
  uint32_t next = 0;
  if (b->zero != BUF_NONE) {
    b->zero = next++;
  }
  /* an output past the main one is written somewhere and dropped */
  b->pl->discard = BUF_NONE;
  for (int pass = 0; pass < 2; pass++) {
    const DAW_DEVICE_TYPE *t;
    for (size_t i = 0;
         (t = pass ? daw_device_runtime_at(i) : daw_device_type_at(i)); i++) {
      uint32_t no;
      daw_device_outputs(t, &no);
      if (no > 1 && b->pl->discard == BUF_NONE) {
        b->pl->discard = next++;
      }
    }
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    b->post_fx[i] = b->tapped[i] ? next++ : BUF_NONE;
    b->post_mix[i] =
        b->tapped[i] & (1u << DAW_TAP_POST_MIXER) ? next++ : BUF_NONE;
  }
  b->first_ret = (int)daw_project_first_return(p);
  b->n_ret = daw_project_returns(p);
  for (int k = 0; k < b->n_ret; k++) {
    b->ret_in[k] = next++;
  }
  b->pl->n_bufs = next;
  return !b->failed;
}

/* --- delay compensation (d9b) ----------------------------------------------
 * Each buffer's latency followed through the ops in order, as a process
 * runs them: a device adds its own to its main input's; where two meet
 * -- a sum, a device's sidechain beside its main input -- the earlier
 * is delayed in place to the later (Ableton's whole graph: tracks,
 * groups, sends and returns, sidechains, a rack's chains). What the
 * master ends on is the plan's latency; each stem is delayed to it on
 * its own, and each device remembers its input's (its lanes are read
 * that far back). Every process runs the same ops: the latencies are
 * the build's. */

/* a delay of n frames by key k: its index (b->failed: none), its state
 * prev's if prev had one by that key and length */
static uint32_t delay_make(BUILD *b, uint64_t k, uint32_t n) {
  DAW_PLAN *pl = b->pl;
  if (!grow(&pl->delays, &pl->cap_delays, pl->n_delays, sizeof(DELAY))) {
    fail(b, "out of memory");
    return 0;
  }
  DELAY d = {.key = k, .n = n};
  for (size_t i = 0; b->prev && i < b->prev->n_delays; i++) {
    DELAY *o = &b->prev->delays[i];
    if (o->key != k || o->given) {
      continue;
    }
    if (o->n == n) {
      d.st = o->st;
      d.borrowed = 1;
      d.from = (uint32_t)i;
      d.seed = NULL;
      o->given = 1; /* undone on failure */
      break;
    }
    /* resized (d9c): a new ring, prev's frames copied in at the start
     * (prev is freed only after the realtime side let it go) */
    d.seed = o->st;
    d.seed_n = o->n;
  }
  if (!d.st) {
    d.st = calloc(1, sizeof(DELAY_ST) + (size_t)n * 2 * sizeof(float));
    if (!d.st) {
      fail(b, "out of memory");
      return 0;
    }
  }
  pl->delays[pl->n_delays] = d;
  return (uint32_t)pl->n_delays++;
}

/* buffer buf late by `by` more frames: a delay in its way, now */
static void delay_put(BUILD *b, int64_t *lat, uint32_t buf, int64_t by,
                      uint64_t k) {
  const uint32_t n = by > DELAY_MAX ? DELAY_MAX : (uint32_t)by;
  const uint32_t d = delay_make(b, k, n);
  if (b->failed) {
    return;
  }
  emit(b, (OP){.kind = OP_DELAY, .dst = buf, .inst = d});
  lat[buf] += n;
}

/* Reduced Latency When Monitoring (d9c, Ableton's; the project's
 * option, live plans only): a monitored track -- an audio track on In,
 * or on Auto armed; a MIDI track armed -- isn't delayed where it meets
 * the rest, and the rest isn't delayed for it: heard early. */
static int monitored(const DAW_TRACK *t) {
  if (t->kind == DAW_TRACK_AUDIO) {
    return t->monitor == DAW_MONITOR_IN ||
           (t->monitor == DAW_MONITOR_AUTO && t->arm);
  }
  return t->kind == DAW_TRACK_MIDI && t->arm;
}

/* an op's source is a monitored track's way out or send */
static int exempt(const BUILD *b, uint64_t k) {
  if (!b->live || !b->p->reduced_latency ||
      (k >> 60 != K_OUT && k >> 60 != K_SEND)) {
    return 0;
  }
  const int t = track_by_id(b->p, key_id(k));
  return t >= 0 && monitored(b->p->tracks[t]);
}

/* buffers x and y meeting: the earlier delayed to the later (none held
 * yet: it goes with the other) */
static void meet(BUILD *b, int64_t *lat, uint32_t x, uint32_t y, uint64_t kx,
                 uint64_t ky) {
  if (lat[x] == LAT_NONE || lat[y] == LAT_NONE || lat[x] == lat[y]) {
    return;
  }
  if (lat[x] < lat[y]) {
    delay_put(b, lat, x, lat[y] - lat[x], kx);
  } else {
    delay_put(b, lat, y, lat[x] - lat[y], ky);
  }
}

static void compensate(BUILD *b) {
  DAW_PLAN *pl = b->pl;
  int64_t *lat = malloc((pl->n_bufs ? pl->n_bufs : 1) * sizeof(int64_t));
  /* a sum of monitored tracks' alone so far (exempt: early) */
  uint8_t *early = calloc(pl->n_bufs ? pl->n_bufs : 1, 1);
  OP *ops = pl->ops;
  const size_t n = pl->n_ops;
  if (!lat || !early) {
    free(lat);
    free(early);
    fail(b, "out of memory");
    return;
  }
  for (uint32_t i = 0; i < pl->n_bufs; i++) {
    lat[i] = LAT_NONE;
  }
  pl->ops = NULL;
  pl->n_ops = pl->cap_ops = 0;
  for (size_t i = 0; i < n && !b->failed; i++) {
    OP o = ops[i];
    const uint64_t role = (uint64_t)ROLE_SRC << 56;
    switch (o.kind) {
    case OP_CLEAR:
      lat[o.dst] = LAT_NONE;
      early[o.dst] = 0;
      break;
    case OP_COPY:
    case OP_SPLIT:
      lat[o.dst] = lat[o.src];
      early[o.dst] = early[o.src];
      break;
    case OP_AUDIO:
      lat[o.dst] = 0;
      early[o.dst] = 0;
      break;
    case OP_DEVICE: {
      INST *in = &pl->inst[o.inst];
      for (uint32_t k = 0; k < in->n_in; k++) {
        const uint32_t aux = in->in_buf[k];
        if (aux == BUF_MAIN || aux == b->zero) {
          continue;
        }
        if (lat[o.dst] == LAT_NONE) {
          lat[o.dst] = lat[aux]; /* silent: as late as what keys it */
        }
        meet(b, lat, aux, o.dst, o.key | (uint64_t)(ROLE_AUX + k) << 56,
             o.key | (uint64_t)ROLE_DST << 56);
      }
      in->in_lat = lat[o.dst] == LAT_NONE ? 0 : lat[o.dst];
      lat[o.dst] = in->in_lat + in->latency;
      break;
    }
    case OP_MIX: {
      const int ex = early[o.src] || exempt(b, o.key);
      const int64_t own = lat[o.src] == LAT_NONE ? 0 : lat[o.src];
      if (lat[o.dst] == LAT_NONE || (early[o.dst] && !ex)) {
        /* the first in, or the first not early: the sum's latency */
        lat[o.dst] = lat[o.src];
        early[o.dst] = (uint8_t)ex;
      } else if (!ex && !early[o.dst]) {
        meet(b, lat, o.src, o.dst, o.key | role,
             o.key | (uint64_t)ROLE_DST << 56);
      }
      if (o.key >> 60 == K_OUT) {
        const int t = track_by_id(b->p, key_id(o.key));
        if (t >= 0) {
          pl->heard[t].lat = lat[o.src] == LAT_NONE ? 0 : lat[o.src];
          pl->heard[t].own = own;
        }
      }
      break;
    }
    case OP_STEM:
      /* its delay set once the master's is known */
      o.delay = lat[o.src] == LAT_NONE ? 0 : (uint32_t)lat[o.src];
      break;
    default:
      break;
    }
    emit(b, o);
  }
  /* the master's latency: every stem delayed to it */
  const int64_t total = lat[pl->master] == LAT_NONE ? 0 : lat[pl->master];
  free(ops);
  free(lat);
  free(early);
  if (b->failed) {
    return;
  }
  pl->latency = total;
  for (size_t i = 0; i < pl->n_ops && !b->failed; i++) {
    OP *o = &pl->ops[i];
    if (o->kind != OP_STEM) {
      continue;
    }
    const int64_t by = total - (int64_t)o->delay;
    o->delay = 0;
    if (by > 0) {
      const uint32_t d =
          delay_make(b, o->key, by > DELAY_MAX ? DELAY_MAX : (uint32_t)by);
      o = &pl->ops[i];
      o->delay = b->failed ? 0 : 1 + d;
    }
  }
}

/* the tracks' mute and solo copied for the realtime side, worked out */
static int heard(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  DAW_PLAN *pl = b->pl;
  pl->heard = calloc(p->n_tracks ? p->n_tracks : 1, sizeof(HEARD));
  if (!pl->heard) {
    fail(b, "out of memory");
    return 0;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    pl->heard[i] = (HEARD){.id = t->id,
                           .parent = t->parent,
                           .ret = t->kind == DAW_TRACK_RETURN,
                           .mute = (uint8_t)!!t->chain.mixer.mute,
                           .solo = (uint8_t)!!t->chain.mixer.solo};
  }
  pl->n_heard = p->n_tracks;
  heard_work(pl);
  return 1;
}

static int check_tree(const DAW_PROJECT *p, BUILD *b) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    int parent = p->tracks[i]->parent;
    if (parent >= (int)i ||
        (parent >= 0 && p->tracks[parent]->kind != DAW_TRACK_GROUP)) {
      fail(b, "a track's parent isn't a group track before it");
      return 0;
    }
  }
  return 1;
}

/* prev's MIDI effects not in pl: the instruments on their tracks into
 * pl's panic (d11) */
static int panic(DAW_PLAN *pl, const DAW_PLAN *prev) {
  for (size_t j = 0; prev && j < prev->n_nodes; j++) {
    const uint32_t id = prev->inst[prev->nodes[j].inst].id;
    int kept = 0;
    for (size_t k = 0; k < pl->n_nodes && !kept; k++) {
      kept = pl->inst[pl->nodes[k].inst].id == id;
    }
    for (size_t i = 0; !kept && i < pl->n_targets; i++) {
      if (pl->targets[i].track_id != prev->nodes[j].track_id) {
        continue;
      }
      size_t at = 0;
      while (at < pl->n_panic && pl->panic[at] != pl->targets[i].inst) {
        at++;
      }
      if (at == pl->n_panic) {
        uint32_t *g = realloc(pl->panic, (pl->n_panic + 1) * sizeof(*g));
        if (!g) {
          return 0;
        }
        pl->panic = g;
        pl->panic[pl->n_panic++] = pl->targets[i].inst;
      }
    }
  }
  return 1;
}

/* the instances by id (find), and their event queues */
/* the instances' parameter queues, param_cap each, in one block (again
 * once modulation's ticks are counted in: controls) */
static int queues(DAW_PLAN *pl) {
  size_t params = 0;
  for (size_t i = 0; i < pl->n_inst; i++) {
    params += pl->inst[i].param_cap;
  }
  free(pl->param_q);
  pl->param_q = malloc((params ? params : 1) * sizeof(DAW_PARAM_AT));
  if (!pl->param_q) {
    return 0;
  }
  DAW_PARAM_AT *pq = pl->param_q;
  for (size_t i = 0; i < pl->n_inst; i++) {
    pl->inst[i].params = pq;
    pq += pl->inst[i].param_cap;
  }
  return 1;
}

static int finish(DAW_PLAN *pl) {
  size_t n = pl->n_inst ? pl->n_inst : 1;
  for (size_t i = 0; i < pl->n_inst; i++) {
    uint32_t np = pl->inst[i].type->n_params;
    pl->inst[i].param_cap = np > PARAM_QUEUE_MIN ? np : PARAM_QUEUE_MIN;
  }
  pl->by_id = malloc(n * sizeof(uint32_t));
  pl->note_q = malloc(n * NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  pl->node_out = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT));
  if (!pl->by_id || !pl->note_q || !queues(pl) || !pl->node_out) {
    return 0;
  }
  for (size_t i = 0; i < pl->n_inst; i++) {
    pl->by_id[i] = (uint32_t)i;
    pl->inst[i].notes = pl->note_q + i * NOTE_QUEUE;
  }
  sort_plan = pl;
  qsort(pl->by_id, pl->n_inst, sizeof(uint32_t), by_id);
  return 1;
}

/* --- macros and learned controllers ------------------------------------ */

typedef struct {
  RACK r;
  const DAW_DEVICE *d;
} RACK_AT;

static int rack_cmp(const void *a, const void *b) {
  const uint32_t x = ((const RACK_AT *)a)->r.id, y = ((const RACK_AT *)b)->r.id;
  return x < y ? -1 : x > y;
}

/* every rack in chain c (heard or not: its macros still have values),
 * depth racks around it */
static int racks_in(const DAW_CHAIN *c, RACK_AT **out, size_t *n, size_t *cap,
                    uint32_t depth) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->role == DAW_ROLE_RACK) {
      if (!grow(out, cap, *n, sizeof(RACK_AT))) {
        return 0;
      }
      RACK_AT *ra = &(*out)[(*n)++];
      memset(ra, 0, sizeof(*ra));
      ra->r.id = d->id;
      ra->r.type = d->type;
      ra->r.depth = depth;
      ra->d = d;
      const uint32_t np =
          d->type->n_params < DAW_RACK_ALL ? d->type->n_params : DAW_RACK_ALL;
      memcpy(ra->r.live, d->params, np * sizeof(float));
      memcpy(ra->r.now, d->params, np * sizeof(float));
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (!racks_in(daw_rack_inner(d, k), out, n, cap,
                    depth + (d->type->role == DAW_ROLE_RACK))) {
        return 0;
      }
    }
  }
  return 1;
}

static RACK *find_rack(const DAW_PLAN *pl, uint32_t id) {
  size_t lo = 0, hi = pl->n_racks;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (pl->racks[mid].id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < pl->n_racks && pl->racks[lo].id == id ? &pl->racks[lo] : NULL;
}

/* the device with id's parameter as a target: an instance or a rack;
 * 0 if it isn't in the plan (a muted chain's) or has no such parameter */
static int target(const DAW_PLAN *pl, uint32_t id, uint32_t param, uint32_t *at,
                  int *to_rack, const DAW_PARAM_INFO **info) {
  INST *in = find(pl, id);
  if (in && param < in->type->n_params) {
    *at = (uint32_t)(in - pl->inst);
    *to_rack = 0;
    *info = &in->type->params[param];
    return 1;
  }
  RACK *r = find_rack(pl, id);
  if (r && param < r->type->n_params && param < DAW_RACK_ALL) {
    *at = (uint32_t)(r - pl->racks);
    *to_rack = 1;
    *info = &r->type->params[param];
    return 1;
  }
  return 0;
}

/* --- modulators (d13) ------------------------------------------------- */

/* a route compiled, before its parameter's MODT is made: sorted so the
 * racks' parameters come first, outer racks' first, then the instances';
 * a parameter's routes together, in the project's order */
typedef struct {
  int to_rack;
  uint32_t depth; /* a rack target's */
  uint32_t target, param;
  const DAW_PARAM_INFO *info;
  MODR r;
  uint32_t seq;
} ROUTE_AT;

static int route_cmp(const void *a, const void *b) {
  const ROUTE_AT *x = a, *y = b;
  if (x->to_rack != y->to_rack) {
    return x->to_rack ? -1 : 1;
  }
  if (x->depth != y->depth) {
    return x->depth < y->depth ? -1 : 1;
  }
  if (x->target != y->target) {
    return x->target < y->target ? -1 : 1;
  }
  if (x->param != y->param) {
    return x->param < y->param ? -1 : 1;
  }
  return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/* the ticks a block holds at most: what a modulated parameter may queue */
#define MOD_TICKS (DAW_MAX_BLOCK / DAW_MOD_CR + 1)

static uint32_t **modt_of(DAW_PLAN *pl, const ROUTE_AT *e, uint32_t *n) {
  if (e->to_rack) {
    *n = DAW_RACK_ALL;
    return &pl->racks[e->target].modt;
  }
  *n = pl->inst[e->target].type->n_params;
  return &pl->inst[e->target].modt;
}

/* the racks' routes into modts[] and modr[], each modulated parameter
 * marked on its target; the racks with routes given their modulators'
 * state (prev's, by the rack's id) and the plan a clock; the instances'
 * queues grown for what a block's ticks may give them */
static int modulation(const RACK_AT *ra, size_t n, DAW_PLAN *pl,
                      DAW_PLAN *prev) {
  size_t routes = 0;
  for (size_t i = 0; i < n; i++) {
    routes += ra[i].d->n_routes;
  }
  if (!routes) {
    return 1;
  }
  ROUTE_AT *at = malloc(routes * sizeof(*at));
  pl->modts = malloc(routes * sizeof(MODT));
  pl->modr = malloc(routes * sizeof(MODR));
  if (!at || !pl->modts || !pl->modr) {
    free(at);
    return 0;
  }
  size_t m = 0;
  for (size_t i = 0; i < n; i++) {
    const DAW_DEVICE *d = ra[i].d;
    for (size_t k = 0; k < d->n_routes; k++) {
      const DAW_MOD_ROUTE *r = &d->routes[k];
      ROUTE_AT e = {.r = {(uint32_t)i, r->mod, r->depth}, .seq = (uint32_t)m};
      if (r->mod < DAW_RACK_MODS &&
          target(pl, r->device, r->param, &e.target, &e.to_rack, &e.info) &&
          !(e.info->flags & DAW_PARAM_REBUILD)) {
        e.param = r->param;
        e.depth = e.to_rack ? pl->racks[e.target].depth : 0;
        at[m++] = e;
      }
    }
  }
  qsort(at, m, sizeof(*at), route_cmp);
  int ok = 1;
  for (size_t k = 0; k < m && ok; k++) {
    const ROUTE_AT *e = &at[k];
    const ROUTE_AT *before = k ? &at[k - 1] : NULL;
    if (!before || before->to_rack != e->to_rack ||
        before->target != e->target || before->param != e->param) {
      uint32_t np;
      uint32_t **modt = modt_of(pl, e, &np);
      if (!*modt && !(*modt = calloc(np, sizeof(uint32_t)))) {
        ok = 0;
        break;
      }
      const float base = e->to_rack ? pl->racks[e->target].live[e->param]
                                    : pl->inst[e->target].live[e->param];
      pl->modts[pl->n_modts] = (MODT){.target = e->target,
                                      .param = e->param,
                                      .to_rack = e->to_rack,
                                      .info = e->info,
                                      .base = base,
                                      .sent = base,
                                      .dirty = 1,
                                      .r0 = (uint32_t)pl->n_modr};
      (*modt)[e->param] = (uint32_t)++pl->n_modts;
    }
    pl->modr[pl->n_modr++] = e->r;
    pl->modts[pl->n_modts - 1].n_r++;
    RACK *r = &pl->racks[e->r.rack];
    if (!r->mods) {
      RACK *old = prev ? find_rack(prev, r->id) : NULL;
      if (old && old->mods && !old->given) {
        r->mods = old->mods;
        r->borrowed = 1;
        r->from = (uint32_t)(old - prev->racks);
        old->given = 1; /* undone on failure */
      } else if ((r->mods = malloc(sizeof(DAW_MODS)))) {
        daw_mods_init(r->mods, r->id);
      } else {
        ok = 0;
      }
    }
  }
  free(at);
  if (ok) {
    ok = (pl->shown = calloc(pl->n_modts + 2 * DAW_RACK_MODS * pl->n_racks,
                             sizeof(*pl->shown))) != NULL;
    for (size_t k = 0; ok && k < pl->n_modts; k++) {
      atomic_init(&pl->shown[k], bits_of(pl->modts[k].sent));
    }
  }
  if (ok && !pl->clock) {
    if (prev && prev->clock && !prev->clock_given) {
      pl->clock = prev->clock;
      pl->clock_borrowed = 1;
      prev->clock_given = 1;
    } else {
      ok = (pl->clock = calloc(1, sizeof(MOD_CLOCK))) != NULL;
    }
  }
  /* a block's ticks into the queues: a modulated parameter's, and --
   * once a rack's parameter is modulated (a macro: its fan-out each
   * tick) -- every mapped one's */
  int racks_moved = 0;
  for (size_t k = 0; k < pl->n_modts; k++) {
    racks_moved |= pl->modts[k].to_rack;
    if (!pl->modts[k].to_rack) {
      pl->inst[pl->modts[k].target].param_cap += MOD_TICKS;
      pl->inst[pl->modts[k].target].reached = 1;
    }
  }
  for (size_t k = 0; racks_moved && k < pl->n_maps; k++) {
    if (!pl->maps[k].to_rack) {
      pl->inst[pl->maps[k].target].param_cap += MOD_TICKS;
      pl->inst[pl->maps[k].target].reached = 1;
    }
  }
  for (size_t k = 0; k < pl->n_racks && racks_moved; k++) {
    INST *in = find(pl, BANDS_ID(pl->racks[k].id));
    if (in) { /* its split points */
      in->param_cap += MOD_TICKS * (DAW_RACK_BANDS_MAX - 1);
      in->reached = 1;
    }
  }
  /* room for a lane's move every control period of a block (automate):
   * on its device, or on what its rack's macro maps */
  const uint32_t moves = DAW_MAX_BLOCK / DAW_FX_STEP + 1;
  for (size_t i = 0; i < pl->n_autos; i++) {
    const AUTO *a = &pl->autos[i];
    uint32_t at;
    int to_rack;
    const DAW_PARAM_INFO *info;
    if (a->mixer || !target(pl, a->device, a->param, &at, &to_rack, &info)) {
      continue;
    }
    if (!to_rack) {
      pl->inst[at].param_cap += moves;
      continue;
    }
    const RACK *r = &pl->racks[at];
    if (daw_rack_split_param(a->param)) {
      INST *in = find(pl, BANDS_ID(r->id));
      if (in) {
        in->param_cap += moves;
      }
      continue;
    }
    for (uint32_t m = r->map0; m < r->map0 + r->n_maps; m++) {
      if (!pl->maps[m].to_rack) {
        pl->inst[pl->maps[m].target].param_cap += moves;
      }
    }
  }
  return ok && queues(pl);
}

static int controls(const DAW_PROJECT *p, DAW_PLAN *pl, DAW_PLAN *prev) {
  RACK_AT *ra = NULL;
  size_t n = 0, cap = 0;
  int ok = 1;
  for (size_t i = 0; i < p->n_tracks && ok; i++) {
    ok = racks_in(&p->tracks[i]->chain, &ra, &n, &cap, 0);
  }
  ok = ok && racks_in(&p->master, &ra, &n, &cap, 0);
  size_t maps = 0;
  for (size_t i = 0; ok && i < n; i++) {
    maps += ra[i].d->n_maps;
  }
  if (ok && n) {
    qsort(ra, n, sizeof(*ra), rack_cmp);
    pl->racks = malloc(n * sizeof(RACK));
    pl->maps = malloc((maps ? maps : 1) * sizeof(MAP));
    ok = pl->racks && pl->maps;
  }
  for (size_t i = 0; ok && i < n; i++) {
    pl->racks[i] = ra[i].r;
  }
  pl->n_racks = ok ? n : 0;
  for (size_t i = 0; ok && i < n; i++) {
    RACK *r = &pl->racks[i];
    r->map0 = (uint32_t)pl->n_maps;
    for (size_t m = 0; m < ra[i].d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &ra[i].d->maps[m];
      MAP c = {.macro = mp->macro, .min = mp->min, .max = mp->max};
      if (mp->macro < DAW_MACROS &&
          target(pl, mp->device, mp->param, &c.target, &c.to_rack, &c.info)) {
        c.param = mp->param;
        pl->maps[pl->n_maps++] = c;
      }
    }
    r->n_maps = (uint32_t)pl->n_maps - r->map0;
  }
  ok = ok && modulation(ra, n, pl, prev);
  for (size_t k = 0; ok && k < pl->n_ears; k++) { /* d13b */
    RACK *r = find_rack(pl, pl->ears[k].rack_id);
    if (r && r->mods) {
      pl->ears[k].rack = (int)(r - pl->racks);
      if (!r->heard &&
          !(r->heard = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT)))) {
        ok = 0;
      }
    }
  }
  free(ra);
  if (ok && p->n_learn) {
    pl->learn = malloc(p->n_learn * sizeof(LEARN));
    ok = pl->learn != NULL;
  }
  for (size_t i = 0; ok && i < p->n_learn; i++) {
    LEARN c = {.l = p->learn[i]};
    c.l.msb = 0;
    if (target(pl, c.l.device, c.l.param, &c.target, &c.to_rack, &c.info)) {
      pl->learn[pl->n_learn++] = c;
    }
  }
  if (ok) {
    pl->work = malloc((pl->n_maps + 1) * sizeof(WORK));
    ok = pl->work != NULL;
  }
  return ok;
}

/* the tracks' automation lanes with points, not overridden, compiled
 * (d5c): before the faders' ramps are made (a lane may make a GAIN) */
static void automation(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  DAW_PLAN *pl = b->pl;
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k < t->n_envs && !b->failed; k++) {
      const DAW_ENVELOPE *e = t->envs[k];
      const DAW_PARAM_INFO *info = daw_env_info(p, t, e, NULL);
      /* a frozen track's devices' lanes are in its file (d9e) */
      if (!e->n_points || e->off || !info ||
          (t->frozen && e->kind != DAW_AUTO_MIXER)) {
        continue;
      }
      if (!grow(&pl->autos, &pl->cap_autos, pl->n_autos, sizeof(AUTO))) {
        fail(b, "out of memory");
        return;
      }
      AUTO *a = &pl->autos[pl->n_autos++];
      *a = (AUTO){.mixer = e->kind == DAW_AUTO_MIXER,
                  .device = e->device,
                  .param = e->param,
                  .info = info,
                  .n = e->n_points};
      if (a->mixer) {
        const uint32_t which =
            e->param < DAW_MIXER_SEND ? 0 : 1 + (e->param - DAW_MIXER_SEND);
        a->gain = gain_of(b, t->id, which, &t->chain.mixer, 0);
        a->shift = pl->heard[i].lat;
      } else {
        for (size_t m = 0; m < pl->n_inst; m++) {
          if (pl->inst[m].id == e->device) {
            a->shift = pl->inst[m].in_lat;
          }
        }
      }
      a->frame = malloc(e->n_points * sizeof(*a->frame));
      a->value = malloc(e->n_points * sizeof(*a->value));
      a->curve = malloc(e->n_points * sizeof(*a->curve));
      if (!a->frame || !a->value || !a->curve) {
        fail(b, "out of memory");
        return;
      }
      for (size_t j = 0; j < e->n_points; j++) {
        a->frame[j] = daw_tempo_map_frame(&p->tempo, e->points[j].tick);
        a->value[j] = e->points[j].value;
        a->curve[j] = e->points[j].curve;
      }
    }
  }
  size_t mixer = 0;
  for (size_t i = 0; i < pl->n_autos; i++) {
    mixer += (size_t)pl->autos[i].mixer;
  }
  pl->cap_gev = mixer * (DAW_MAX_BLOCK / DAW_FX_STEP + 2);
  pl->gev = pl->cap_gev ? malloc(pl->cap_gev * sizeof(*pl->gev)) : NULL;
  if (pl->cap_gev && !pl->gev) {
    fail(b, "out of memory");
  }
  pl->auto_next = -1;
}

DAW_PLAN *daw_plan_build(const DAW_PROJECT *p, DAW_PLAN *prev, char *err,
                         size_t errlen) {
  return daw_plan_build_host(p, prev, NULL, err, errlen);
}

/* --- the ops' dependencies (ctui-wm's notes/daw-threads.md p0, p1) -----
 * What each op waits for when the ops run on several threads: for each
 * thing it reads -- a buffer, an instance's state (a band split's parts
 * read its first's), a meter, a stem, an audio track's player -- the
 * last op before it to write that; for each it writes, that op too and
 * every op that read it since (a rack's input copied out before the
 * buffer's cleared). The discard, the zero buffer and the stems' scratch
 * don't count (per thread then, or never written). */

typedef struct {
  uint32_t op, next; /* a reader since the last write; next: UINT32_MAX */
} READER;

typedef struct {
  uint32_t *last;    /* by thing: the op that wrote it last, UINT32_MAX */
  uint32_t *readers; /* by thing: its readers since (a list in rd) */
  READER *rd;
  size_t n_rd, cap_rd;
  uint32_t buf0, inst0, meter0, stem0, audio0, n;
  uint32_t *deps;
  size_t n_deps, cap_deps;
  int failed;
} DEPS;

static void dep_add(DEPS *d, size_t from, uint32_t op) {
  for (size_t k = from; k < d->n_deps; k++) {
    if (d->deps[k] == op) {
      return;
    }
  }
  if (!grow(&d->deps, &d->cap_deps, d->n_deps, sizeof(uint32_t))) {
    d->failed = 1;
    return;
  }
  d->deps[d->n_deps++] = op;
}

static uint32_t buf_thing(const DAW_PLAN *pl, const DEPS *d, uint32_t buf) {
  return buf < pl->n_bufs && buf != pl->discard ? d->buf0 + buf : UINT32_MAX;
}

/* an op's reads and writes, worked out before they're applied */
typedef struct {
  uint32_t r[DAW_MAX_BUSES + 4], w[2];
  int nr, nw;
} USES;

static void reads(const DEPS *d, USES *u, uint32_t thing) {
  if (thing < d->n && u->nr < (int)(sizeof u->r / sizeof u->r[0])) {
    u->r[u->nr++] = thing;
  }
}

static void writes(const DEPS *d, USES *u, uint32_t thing) {
  if (thing < d->n) {
    u->w[u->nw++] = thing;
  }
}

static void uses_of(const DAW_PLAN *pl, const DEPS *d, const OP *op, USES *u) {
  u->nr = u->nw = 0;
  const uint32_t dst = buf_thing(pl, d, op->dst);
  const uint32_t src = buf_thing(pl, d, op->src);
  switch (op->kind) {
  case OP_CLEAR:
    writes(d, u, dst);
    break;
  case OP_COPY:
    reads(d, u, src);
    writes(d, u, dst);
    break;
  case OP_DEVICE: {
    const INST *in = &pl->inst[op->inst];
    reads(d, u, dst);
    for (uint32_t k = 0; k < in->n_in; k++) {
      if (in->in_buf[k] != BUF_MAIN) {
        reads(d, u, buf_thing(pl, d, in->in_buf[k]));
      }
    }
    reads(d, u, d->inst0 + op->inst);
    writes(d, u, dst);
    writes(d, u, d->inst0 + op->inst);
    break;
  }
  case OP_SPLIT:
    reads(d, u, src);
    if (op->split == DAW_RACK_BANDS) {
      reads(d, u, d->inst0 + op->inst);
      if (op->part == 0) {
        writes(d, u, d->inst0 + op->inst);
      }
    }
    writes(d, u, dst);
    break;
  case OP_MIX:
    reads(d, u, src);
    reads(d, u, dst);
    writes(d, u, dst);
    break;
  case OP_SCALE:
  case OP_DELAY:
    reads(d, u, dst);
    writes(d, u, dst);
    break;
  case OP_METER:
    reads(d, u, src);
    reads(d, u, d->meter0 + op->inst);
    writes(d, u, d->meter0 + op->inst);
    break;
  case OP_STEM:
    reads(d, u, src);
    reads(d, u, d->stem0 + op->inst);
    writes(d, u, d->stem0 + op->inst);
    break;
  case OP_AUDIO:
    reads(d, u, d->audio0 + op->inst);
    writes(d, u, dst);
    writes(d, u, d->audio0 + op->inst);
    break;
  }
}

static int written(const USES *u, uint32_t thing) {
  for (int k = 0; k < u->nw; k++) {
    if (u->w[k] == thing) {
      return 1;
    }
  }
  return 0;
}

static void deps_op(DEPS *d, uint32_t i, const USES *u) {
  const size_t from = d->n_deps;
  for (int k = 0; k < u->nr; k++) {
    if (d->last[u->r[k]] != UINT32_MAX) {
      dep_add(d, from, d->last[u->r[k]]);
    }
  }
  for (int k = 0; k < u->nw; k++) {
    const uint32_t t = u->w[k];
    if (d->last[t] != UINT32_MAX) {
      dep_add(d, from, d->last[t]);
    }
    for (uint32_t r = d->readers[t]; r != UINT32_MAX; r = d->rd[r].next) {
      if (d->rd[r].op != i) {
        dep_add(d, from, d->rd[r].op);
      }
    }
  }
  for (int k = 0; k < u->nr; k++) {
    const uint32_t t = u->r[k];
    if (written(u, t)) {
      continue;
    }
    if (!grow(&d->rd, &d->cap_rd, d->n_rd, sizeof(READER))) {
      d->failed = 1;
      return;
    }
    d->rd[d->n_rd] = (READER){i, d->readers[t]};
    d->readers[t] = (uint32_t)d->n_rd++;
  }
  for (int k = 0; k < u->nw; k++) {
    d->last[u->w[k]] = i;
    d->readers[u->w[k]] = UINT32_MAX;
  }
}

/* a pool's run state (p2): each task's waits left, the queue, the edges
 * freed, the threads' scratch -- thread 0's the plan's own */
static void scratch_free(DAW_PLAN *pl) {
  for (unsigned k = 1; k < pl->n_scratch; k++) {
    free(pl->scratch[k].ramp2);
    free(pl->scratch[k].stem_buf);
    free(pl->scratch[k].discard);
  }
  free(pl->scratch);
  free(pl->busy);
  free(pl->parks);
  free(pl->n_park);
  pl->scratch = NULL;
  pl->busy = NULL;
  pl->parks = NULL;
  pl->n_park = NULL;
  pl->n_scratch = 0;
}

static uint32_t async_count(const DAW_PLAN *pl) {
  uint32_t n = 0;
  for (size_t i = 0; i < pl->n_inst; i++) {
    n += pl->inst[i].type->start != NULL;
  }
  return n;
}

static int pool_state(DAW_PLAN *pl) {
  const size_t nt = pl->n_tasks ? pl->n_tasks : 1;
  const size_t ne = pl->tout_at[pl->n_tasks] + 1;
  free(pl->left);
  free(pl->slots);
  free(pl->freed);
  pl->left = malloc(nt * sizeof(*pl->left));
  pl->slots = calloc(nt, sizeof(*pl->slots));
  pl->freed = calloc(ne, 1);
  if (!pl->left || !pl->slots || !pl->freed) {
    return 0;
  }
  const unsigned threads = daw_pool_threads(pl->pool);
  const uint32_t n_async = async_count(pl);
  if (pl->n_scratch == threads && pl->n_async == n_async) {
    return 1;
  }
  scratch_free(pl);
  pl->n_async = n_async;
  pl->scratch = calloc(threads, sizeof(SCRATCH));
  pl->busy = calloc(threads, sizeof(*pl->busy));
  pl->parks = calloc((size_t)threads * (n_async ? n_async : 1), sizeof(PARK));
  pl->n_park = calloc(threads, sizeof(*pl->n_park));
  if (!pl->scratch || !pl->busy || !pl->parks || !pl->n_park) {
    return 0;
  }
  pl->n_scratch = threads;
  const size_t block = (size_t)DAW_MAX_BLOCK * 2 * sizeof(float);
  pl->scratch[0] =
      (SCRATCH){pl->ramp2, pl->stem_buf,
                pl->discard == BUF_NONE
                    ? NULL
                    : pl->bufs + (size_t)pl->discard * DAW_MAX_BLOCK * 2};
  for (unsigned k = 1; k < threads; k++) {
    SCRATCH *sc = &pl->scratch[k];
    sc->ramp2 = malloc(block);
    sc->stem_buf = malloc(block);
    sc->discard = pl->discard == BUF_NONE ? NULL : malloc(block);
    if (!sc->ramp2 || !sc->stem_buf ||
        (pl->discard != BUF_NONE && !sc->discard)) {
      return 0;
    }
  }
  return 1;
}

int daw_plan_pool(DAW_PLAN *pl, DAW_POOL *pool) {
#ifdef DAW_PROFILE
  /* the clock's counters are one thread's: profiled, the ops in order */
  (void)pl;
  (void)pool;
  return 1;
#else
  if (!pool || daw_pool_threads(pool) < 2) {
    pl->pool = NULL;
    /* its plugins' round trips overlapped on one thread still (p4) */
    return !async_count(pl) || pool_state(pl);
  }
  pl->pool = pool;
  if (!pool_state(pl)) {
    pl->pool = NULL;
    return 0;
  }
  return 1;
#endif
}

void daw_plan_wake(DAW_PLAN *pl) { daw_pool_wake(pl->pool); }

void daw_plan_rest(DAW_PLAN *pl) { daw_pool_rest(pl->pool); }

void daw_plan_cost(DAW_PLAN *pl, uint64_t *wall, uint64_t *work) {
  *wall = pl->cost_wall;
  *work = pl->cost_work;
  pl->cost_wall = pl->cost_work = 0;
}

/* the ops as tasks (p2; the plan's comment on task_at): made with the
 * dependencies, again after a shuffle. Task ids follow their first ops,
 * so a task waits only for lower ones. */
static void tasks_free(DAW_PLAN *pl) {
  free(pl->task_at);
  free(pl->task_ops);
  free(pl->tdeps);
  free(pl->tout_at);
  free(pl->touts);
  free(pl->drop_op);
  free(pl->tprio);
  free(pl->left);
  free(pl->slots);
  free(pl->freed);
  pl->task_at = pl->task_ops = pl->tdeps = pl->tout_at = pl->touts =
      pl->drop_op = pl->tprio = NULL;
  pl->left = NULL;
  pl->slots = NULL;
  pl->freed = NULL;
  pl->n_tasks = 0;
}

static int tasks(DAW_PLAN *pl) {
  tasks_free(pl);
  const size_t n = pl->n_ops, n1 = n ? n : 1;
  uint32_t *n_out = calloc(n1, sizeof(uint32_t));
  uint32_t *task_of = malloc(n1 * sizeof(uint32_t));
  uint32_t *first = malloc(n1 * sizeof(uint32_t));
  int ok = n_out && task_of && first;
  for (size_t i = 0; ok && i < n; i++) {
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      n_out[pl->deps[k]]++;
    }
  }
  uint32_t nt = 0;
  for (size_t i = 0; ok && i < n; i++) {
    const uint32_t nd = pl->dep_at[i + 1] - pl->dep_at[i];
    const uint32_t d = nd == 1 ? pl->deps[pl->dep_at[i]] : 0;
    if (nd == 1 && n_out[d] == 1) {
      task_of[i] = task_of[d];
    } else {
      first[nt] = (uint32_t)i;
      task_of[i] = nt++;
    }
  }
  /* each task's ops in order; its waits (its first op's, by task),
   * then who waits for it */
  pl->n_tasks = nt;
  const size_t nt1 = nt ? nt : 1;
  pl->task_at = calloc(nt1 + 1, sizeof(uint32_t));
  pl->task_ops = malloc(n1 * sizeof(uint32_t));
  pl->tdeps = calloc(nt1, sizeof(uint32_t));
  pl->tout_at = calloc(nt1 + 1, sizeof(uint32_t));
  pl->tprio = calloc(nt1, sizeof(uint32_t));
  uint32_t *fill = calloc(nt1 + 1, sizeof(uint32_t));
  uint32_t *from = malloc((pl->dep_at[n] + 1) * sizeof(uint32_t));
  ok = ok && pl->task_at && pl->task_ops && pl->tdeps && pl->tout_at &&
       pl->tprio && fill && from;
  for (size_t i = 0; ok && i < n; i++) {
    pl->task_at[task_of[i] + 1]++;
  }
  for (uint32_t t = 0; ok && t < nt; t++) {
    pl->task_at[t + 1] += pl->task_at[t];
  }
  for (size_t i = 0; ok && i < n; i++) {
    const uint32_t t = task_of[i];
    pl->task_ops[pl->task_at[t] + fill[t]++] = (uint32_t)i;
  }
  /* the edges: from[] the waited task of each of a task's waits */
  size_t n_e = 0;
  uint32_t *e_at = calloc(nt1 + 1, sizeof(uint32_t));
  ok = ok && e_at;
  for (uint32_t t = 0; ok && t < nt; t++) {
    e_at[t] = (uint32_t)n_e;
    const uint32_t i = first[t];
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      const uint32_t f = task_of[pl->deps[k]];
      int seen = 0;
      for (size_t q = e_at[t]; q < n_e; q++) {
        seen |= from[q] == f;
      }
      if (!seen) {
        from[n_e++] = f;
        pl->tout_at[f + 1]++;
      }
    }
    pl->tdeps[t] = (uint32_t)(n_e - e_at[t]);
  }
  if (ok) {
    e_at[nt] = (uint32_t)n_e;
  }
  pl->touts = malloc((n_e + 1) * sizeof(uint32_t));
  pl->drop_op = calloc(n_e + 1, sizeof(uint32_t));
  ok = ok && pl->touts && pl->drop_op;
  for (uint32_t t = 0; ok && t < nt; t++) {
    pl->tout_at[t + 1] += pl->tout_at[t];
    fill[t] = 0;
  }
  for (uint32_t t = 0; ok && t < nt; t++) {
    /* a mix starting t, waiting for f only through its source: the edge
     * f -> t freed while it's silent -- unless another of its waits is
     * in f too */
    const uint32_t i = first[t];
    const uint32_t ms = pl->mix_src[i];
    uint32_t mf = UINT32_MAX;
    if (ms) {
      mf = task_of[ms - 1];
      for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
        if (pl->deps[k] != ms - 1 && task_of[pl->deps[k]] == mf) {
          mf = UINT32_MAX;
        }
      }
    }
    for (uint32_t q = e_at[t]; q < e_at[t + 1]; q++) {
      const uint32_t f = from[q];
      const uint32_t e = pl->tout_at[f] + fill[f]++;
      pl->touts[e] = t;
      pl->drop_op[e] = f == mf ? i + 1 : 0;
    }
  }
  /* the priorities, from the last task back */
  for (uint32_t t = nt; ok && t-- > 0;) {
    uint32_t w = 0, m = 0;
    for (uint32_t k = pl->task_at[t]; k < pl->task_at[t + 1]; k++) {
      w += pl->ops[pl->task_ops[k]].kind == OP_DEVICE ? 8 : 1;
    }
    for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
      m = pl->tprio[pl->touts[e]] > m ? pl->tprio[pl->touts[e]] : m;
    }
    pl->tprio[t] = w + m;
  }
  free(e_at);
  free(fill);
  free(from);
  free(first);
  free(task_of);
  free(n_out);
  if (!ok) {
    tasks_free(pl);
    return 0;
  }
  /* a pool's run state follows the tasks (a shuffle makes them again);
   * a plan with plugins has it on one thread too (p4) */
  return (!pl->pool && !async_count(pl)) || pool_state(pl);
}

static int deps(DAW_PLAN *pl) {
  uint32_t stems = 0;
  for (size_t i = 0; i < pl->n_ops; i++) {
    if (pl->ops[i].kind == OP_STEM && pl->ops[i].inst + 1 > stems) {
      stems = pl->ops[i].inst + 1;
    }
  }
  DEPS d = {.buf0 = 0, .inst0 = pl->n_bufs};
  d.meter0 = d.inst0 + (uint32_t)pl->n_inst;
  d.stem0 = d.meter0 + (uint32_t)pl->n_meters;
  d.audio0 = d.stem0 + stems;
  d.n = d.audio0 + (uint32_t)pl->n_audio;
  const size_t things = d.n ? d.n : 1;
  d.last = malloc(things * sizeof(uint32_t));
  d.readers = malloc(things * sizeof(uint32_t));
  free(pl->dep_at);
  free(pl->deps);
  free(pl->mix_src);
  pl->deps = NULL;
  pl->dep_at = malloc((pl->n_ops + 1) * sizeof(uint32_t));
  pl->mix_src = calloc(pl->n_ops ? pl->n_ops : 1, sizeof(uint32_t));
  if (!d.last || !d.readers || !pl->dep_at || !pl->mix_src) {
    free(d.last);
    free(d.readers);
    return 0;
  }
  memset(d.last, 0xff, things * sizeof(uint32_t));
  memset(d.readers, 0xff, things * sizeof(uint32_t));
  for (size_t i = 0; i < pl->n_ops && !d.failed; i++) {
    USES u;
    pl->dep_at[i] = (uint32_t)d.n_deps;
    const OP *op = &pl->ops[i];
    uses_of(pl, &d, op, &u);
    const uint32_t src = buf_thing(pl, &d, op->src);
    const uint32_t dst = buf_thing(pl, &d, op->dst);
    if (op->kind == OP_MIX && src < d.n && dst < d.n &&
        d.last[src] != UINT32_MAX && d.last[src] != d.last[dst]) {
      /* the source's writer, unless it's waited for as the dst's too */
      int also = 0;
      for (uint32_t r = d.readers[dst]; r != UINT32_MAX; r = d.rd[r].next) {
        also |= d.rd[r].op == d.last[src];
      }
      pl->mix_src[i] = also ? 0 : d.last[src] + 1;
    }
    deps_op(&d, (uint32_t)i, &u);
  }
  pl->dep_at[pl->n_ops] = (uint32_t)d.n_deps;
  pl->deps = d.deps;
  free(d.last);
  free(d.readers);
  free(d.rd);
  if (d.failed || !tasks(pl)) {
    return 0;
  }
#ifdef DAW_PROFILE
  free(pl->prof_op);
  pl->prof_op = calloc(pl->n_ops ? pl->n_ops : 1, sizeof(uint64_t));
  if (!pl->prof_op) {
    return 0;
  }
#endif
  return !d.failed;
}

static DAW_PLAN *build(const DAW_PROJECT *p, DAW_PLAN *prev,
                       const struct DAW_HOST *host, int live, char *err,
                       size_t errlen);

DAW_PLAN *daw_plan_build_host(const DAW_PROJECT *p, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return build(p, prev, host, 0, err, errlen);
}

DAW_PLAN *daw_plan_build_live(const DAW_PROJECT *p, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen) {
  return build(p, prev, host, 1, err, errlen);
}

static DAW_PLAN *build(const DAW_PROJECT *p, DAW_PLAN *prev,
                       const struct DAW_HOST *host, int live, char *err,
                       size_t errlen) {
  DAW_PLAN *pl = calloc(1, sizeof(*pl));
  BUILD b = {.p = p,
             .pl = pl,
             .err = err,
             .errlen = errlen,
             .prev = prev,
             .host = host,
             .live = live};
  if (!pl) {
    if (errlen) {
      snprintf(err, errlen, "out of memory");
    }
    return NULL;
  }
  if (check_tree(p, &b) && heard(&b) && sidechains(&b)) {
    for (int k = 0; k < b.n_ret; k++) {
      emit(&b, (OP){.kind = OP_CLEAR, .dst = b.ret_in[k]});
    }
    for (size_t i = 0; i < p->n_tracks; i++) {
      if (b.tapped[i]) {
        prebuild(&b, (int)i);
      }
    }
    uint32_t master = buf_take(&b);
    pl->master = master;
    pl->key_root = p->key_root;
    pl->key_scale = p->key_scale;
    build_children(&b, -1, master);
    build_chain(&b, &p->master, master, UINT32_MAX, ALL);
    /* at 1 the same bits: the fader's live */
    emit(&b, (OP){.kind = OP_SCALE,
                  .dst = master,
                  .gain = gain_of(&b, 0, 0, &p->master.mixer, 0)});
    emit(&b, (OP){.kind = OP_METER, .src = master, .gl = 1.0f, .gr = 1.0f});
    compensate(&b);
  }
  automation(&b);
  if (!b.failed) {
    pl->n_meters = p->n_tracks + 1;
    pl->n_in_meters = p->n_tracks;
    pl->bufs = calloc((size_t)pl->n_bufs * DAW_MAX_BLOCK * 2, sizeof(float));
    pl->meters = calloc(pl->n_meters * DAW_METER_VALUES, sizeof(float));
    pl->in_meters = calloc(pl->n_in_meters * 2 + 1, sizeof(float));
    pl->ramps = malloc((pl->n_gains + 1) * DAW_MAX_BLOCK * 2 * sizeof(float));
    pl->ramp2 = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    pl->stem_buf = malloc(DAW_MAX_BLOCK * 2 * sizeof(float));
    for (size_t i = 0; pl->ramps && i < pl->n_gains; i++) {
      pl->gains[i].ramp = pl->ramps + i * DAW_MAX_BLOCK * 2;
    }
    if (!pl->bufs || !pl->meters || !pl->in_meters || !pl->ramps ||
        !pl->ramp2 || !pl->stem_buf || !finish(pl) || !controls(p, pl, prev) ||
        !panic(pl, prev) || !deps(pl)) {
      fail(&b, "out of memory");
    }
  }
  /* the kept instances become this plan's, or go back to prev */
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].borrowed) {
      prev->inst[pl->inst[i].from].given = !b.failed;
      pl->inst[i].borrowed = b.failed;
    }
  }
  for (size_t i = 0; i < pl->n_audio; i++) {
    if (pl->audio[i].borrowed) {
      prev->audio[pl->audio[i].from].given = !b.failed;
      pl->audio[i].borrowed = b.failed;
    }
  }
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (pl->delays[i].borrowed) {
      prev->delays[pl->delays[i].from].given = !b.failed;
      pl->delays[i].borrowed = b.failed;
    }
  }
  for (size_t i = 0; i < pl->n_racks; i++) {
    if (pl->racks[i].borrowed) {
      prev->racks[pl->racks[i].from].given = !b.failed;
      pl->racks[i].borrowed = b.failed;
    }
  }
  if (pl->clock_borrowed) {
    prev->clock_given = !b.failed;
    pl->clock_borrowed = b.failed;
  }
  free(b.tapped);
  free(b.state);
  free(b.post_fx);
  free(b.post_mix);
  free(b.uses);
  if (b.failed) {
    daw_plan_free(pl);
    return NULL;
  }
  return pl;
}

void daw_plan_free(DAW_PLAN *pl) {
  if (!pl) {
    return;
  }
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (!pl->inst[i].borrowed && !pl->inst[i].given) {
      if (pl->inst[i].type->fini) {
        pl->inst[i].type->fini(pl->inst[i].st);
      }
      free(pl->inst[i].st);
    }
    free(pl->inst[i].shadow);
    free(pl->inst[i].live);
    free(pl->inst[i].modt);
  }
  for (size_t i = 0; i < pl->n_audio; i++) {
    if (!pl->audio[i].borrowed && !pl->audio[i].given) {
      daw_clip_player_free(pl->audio[i].st);
    }
    free(pl->audio[i].regions);
  }
  free(pl->audio);
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (!pl->delays[i].borrowed && !pl->delays[i].given) {
      free(pl->delays[i].st);
    }
  }
  free(pl->delays);
  free(pl->stem_buf);
  for (size_t i = 0; i < pl->n_racks; i++) {
    if (!pl->racks[i].borrowed && !pl->racks[i].given) {
      free(pl->racks[i].mods);
    }
    free(pl->racks[i].modt);
    free(pl->racks[i].heard);
  }
  free(pl->ears);
  if (!pl->clock_borrowed && !pl->clock_given) {
    free(pl->clock);
  }
  free(pl->modts);
  free(pl->modr);
  free((void *)pl->shown);
  free(pl->racks);
  free(pl->maps);
  free(pl->learn);
  free(pl->work);
  free(pl->inst);
  free(pl->by_id);
  free(pl->note_q);
  free(pl->param_q);
  free(pl->ops);
  free(pl->dep_at);
  free(pl->deps);
  free(pl->mix_src);
  tasks_free(pl);
  scratch_free(pl);
#ifdef DAW_PROFILE
  free(pl->prof_op);
#endif
  free(pl->gains);
  free(pl->heard);
  free(pl->chains);
  for (size_t i = 0; i < pl->n_autos; i++) {
    free(pl->autos[i].frame);
    free(pl->autos[i].value);
    free(pl->autos[i].curve);
  }
  free(pl->autos);
  free(pl->gev);
  free(pl->ramps);
  free(pl->ramp2);
  free(pl->targets);
  free(pl->nodes);
  free(pl->links);
  free(pl->node_out);
  free(pl->panic);
  free(pl->bufs);
  free(pl->pending);
  free(pl->meters);
  free(pl->in_meters);
  free(pl);
}

/* a change into the instance's queue for its next block, at offset; a
 * later change to the same parameter at the same offset replaces the one
 * queued. The lanes' (every control period) come before modulation's
 * ticks (d13): each goes in at its offset, the queue sorted by it. */
static void put_at(DAW_PLAN *pl, INST *in, uint32_t index, float v,
                   uint32_t offset) {
  /* a MIDI effect's: it's run before the ticks (the notes its envelopes
   * hear come from it) -- its change a block late, at its start */
  offset = in->type->role == DAW_ROLE_MIDI ? 0 : offset;
  /* after every change at or before offset: the queue sorted by it */
  uint32_t k = in->n_params;
  while (k > 0 && in->params[k - 1].offset > offset) {
    k--;
  }
  for (uint32_t i = k; i-- > 0 && in->params[i].offset == offset;) {
    if (in->params[i].index == index) {
      in->params[i].value = v;
      return;
    }
  }
  if (in->n_params == in->param_cap) {
    pl->dropped++;
    return;
  }
  memmove(in->params + k + 1, in->params + k,
          (in->n_params - k) * sizeof(*in->params));
  in->params[k] = (DAW_PARAM_AT){offset, index, v};
  in->n_params++;
}

/* a parameter set (a knob, a lane, a macro, a learned controller): queued
 * at offset, or -- modulated -- its base, given with its modulation at
 * the next tick */
static void set_at(DAW_PLAN *pl, INST *in, uint32_t index, float v,
                   uint32_t offset) {
  in->live[index] = v;
  if (in->modt && in->modt[index]) {
    MODT *t = &pl->modts[in->modt[index] - 1];
    t->base = v;
    t->dirty = 1;
    return;
  }
  put_at(pl, in, index, v, offset);
}

/* the same at the block's start */
static void queue_param(DAW_PLAN *pl, INST *in, uint32_t index, float v) {
  set_at(pl, in, index, v, 0);
}

/* a resized delay's ring from the one before it (d9c): what went into
 * that one last, as many frames as both hold, comes out of this one in
 * its order, after silence for the rest (calloc's) */
static void delay_seed(DELAY *d) {
  const DELAY_ST *o = d->seed;
  const uint32_t m = d->n < d->seed_n ? d->n : d->seed_n;
  for (uint32_t k = 1; k <= m; k++) {
    const uint32_t from = (o->pos + d->seed_n - k) % d->seed_n;
    float *to = d->st->ring + (size_t)(d->n - k) * 2;
    to[0] = o->ring[(size_t)from * 2];
    to[1] = o->ring[(size_t)from * 2 + 1];
  }
  d->st->pos = 0;
  d->seed = NULL;
}

static void queue_note(DAW_PLAN *pl, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT ev);

void daw_plan_start(DAW_PLAN *pl) {
  for (size_t i = 0; i < pl->n_pending; i++) {
    const PENDING *q = &pl->pending[i];
    queue_param(pl, &pl->inst[q->inst], q->param, q->v);
  }
  pl->n_pending = 0;
  for (size_t i = 0; i < pl->n_panic; i++) {
    queue_note(pl, pl->panic[i], 0, (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f});
  }
  pl->n_panic = 0;
  for (size_t i = 0; i < pl->n_delays; i++) {
    if (pl->delays[i].seed) {
      delay_seed(&pl->delays[i]);
    }
  }
}

/* a rack's parameter set at offset, and what its macro moves: through
 * the work list, breadth by breadth, never recursing (a macro's targets
 * are deeper racks, so it ends; a list too short drops and counts). A
 * modulated one (d13) is its base, given with its modulation at the next
 * tick -- unless it's that being given (modulated: the first one). */
static void rack_move(DAW_PLAN *pl, uint32_t rack, uint32_t index, float v,
                      uint32_t offset, int modulated) {
  size_t n = 0;
  pl->work[n++] = (WORK){rack, index, v};
  while (n) {
    const WORK w = pl->work[--n];
    RACK *r = &pl->racks[w.rack];
    if (!modulated) {
      r->live[w.index] = w.v;
      if (r->modt && r->modt[w.index]) {
        MODT *t = &pl->modts[r->modt[w.index] - 1];
        t->base = w.v;
        t->dirty = 1;
        continue;
      }
    }
    modulated = 0;
    r->now[w.index] = w.v;
    if (w.index < DAW_RACK_MACRO(0)) {
      chains_heard(pl, r->id, w.v); /* the selector (d9a) */
      continue;
    }
    if (daw_rack_split_param(w.index)) { /* a split point: its bands' */
      INST *in = find(pl, BANDS_ID(r->id));
      if (in) {
        set_at(pl, in, w.index - DAW_RACK_SPLIT(0), w.v, offset);
      }
      continue;
    }
    if (w.index >= DAW_RACK_PARAMS) {
      continue; /* a modulator's: read at its ticks */
    }
    const uint32_t macro = w.index - DAW_RACK_MACRO(0);
    for (uint32_t m = r->map0; m < r->map0 + r->n_maps; m++) {
      const MAP *mp = &pl->maps[m];
      if (mp->macro != macro) {
        continue;
      }
      const float to = daw_map_value(mp->info, mp->min, mp->max, w.v / 127.0);
      if (!mp->to_rack) {
        set_at(pl, &pl->inst[mp->target], mp->param, to, offset);
      } else if (n < pl->n_maps + 1) {
        pl->work[n++] = (WORK){mp->target, mp->param, to};
      } else {
        pl->dropped++;
      }
    }
  }
}

static int param_at(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                    float value, uint32_t offset) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  value = daw_param_clamp(info, value);
  if (to_rack) {
    rack_move(pl, at, index, value, offset, 0);
  } else {
    set_at(pl, &pl->inst[at], index, value, offset);
  }
  return 1;
}

int daw_plan_param(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float value) {
  return param_at(pl, device_id, index, value, 0);
}

int daw_plan_learn(DAW_PLAN *pl, const DAW_MIDI_EVENT *ev) {
  int took = 0;
  for (size_t i = 0; i < pl->n_learn; i++) {
    LEARN *c = &pl->learn[i];
    const float now = c->to_rack ? pl->racks[c->target].live[c->l.param]
                                 : pl->inst[c->target].live[c->l.param];
    float v;
    if (!daw_learn_take(&c->l, ev, c->info, now, &v)) {
      continue;
    }
    took = 1;
    if (v == now) {
      continue;
    }
    if (c->to_rack) {
      rack_move(pl, c->target, c->l.param, v, 0, 0);
    } else {
      queue_param(pl, &pl->inst[c->target], c->l.param, v);
    }
  }
  return took;
}

int daw_plan_modulated(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                       float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  const uint32_t *modt = to_rack ? pl->racks[at].modt : pl->inst[at].modt;
  if (modt && modt[index]) {
    *out = pl->modts[modt[index] - 1].sent;
    return 2;
  }
  *out = to_rack ? pl->racks[at].live[index] : pl->inst[at].live[index];
  return 1;
}

int daw_plan_mod_now(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                     float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!pl || !pl->shown ||
      !target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  const uint32_t *modt = to_rack ? pl->racks[at].modt : pl->inst[at].modt;
  if (!modt || !modt[index]) {
    return 0;
  }
  *out = float_of(
      atomic_load_explicit(&pl->shown[modt[index] - 1], memory_order_relaxed));
  return 1;
}

int daw_plan_rack_mod(const DAW_PLAN *pl, uint32_t rack_id, int k, float *value,
                      float *phase) {
  const RACK *r = pl && pl->shown && k >= 0 && k < DAW_RACK_MODS
                      ? find_rack(pl, rack_id)
                      : NULL;
  if (!r || !r->mods) {
    return 0;
  }
  const _Atomic uint32_t *at =
      pl->shown + pl->n_modts +
      2 * (DAW_RACK_MODS * (size_t)(r - pl->racks) + (size_t)k);
  *value = float_of(atomic_load_explicit(&at[0], memory_order_relaxed));
  *phase = float_of(atomic_load_explicit(&at[1], memory_order_relaxed));
  return 1;
}

int daw_plan_value(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  *out = to_rack ? pl->racks[at].live[index] : pl->inst[at].live[index];
  return 1;
}

void daw_plan_controller(DAW_PLAN *pl, size_t track, uint32_t controller,
                         float value) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *t = &pl->targets[i];
    INST *in = &pl->inst[t->inst];
    int k = t->track == track && in->type->midi_param
                ? in->type->midi_param(in->type, controller)
                : -1;
    /* an instrument behind several zones of one track: the same change */
    if (k >= 0 && (uint32_t)k < in->type->n_params) {
      const DAW_PARAM_INFO *pi = &in->type->params[k];
      float v = value;
      /* a bend (-1..1) onto a parameter of 0..1 or so (a plugin's
       * normalized one): its middle at rest */
      if (controller == DAW_CTL_BEND && pi->min >= 0.0f) {
        v = pi->min + (value + 1.0f) * 0.5f * (pi->max - pi->min);
      }
      queue_param(pl, in, (uint32_t)k, daw_param_clamp(pi, v));
    }
  }
}

void daw_plan_shadow(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                     float value) {
  INST *in = find(pl, device_id);
  if (in && index < in->type->n_params) {
    in->shadow[index] = daw_param_clamp(&in->type->params[index], value);
  }
}

uint32_t daw_plan_dropped(const DAW_PLAN *pl) { return pl->dropped; }

void daw_transport_at(DAW_TRANSPORT *t, const DAW_TEMPO_MAP *m, uint32_t rate,
                      int64_t frame, int playing) {
  const int64_t tick = daw_tempo_map_tick(m, frame);
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  t->rate = rate;
  t->playing = (uint32_t)playing;
  t->frame = frame;
  t->beat = (double)tick / DAW_PPQN;
  /* frames per beat = PPQN * num / den */
  t->bpm = s->rate.num ? (double)rate * 60.0 * (double)s->rate.den /
                             ((double)s->rate.num * DAW_PPQN)
                       : 0.0;
  t->beats_per_bar = s->beats_per_bar;
  t->beat_unit = s->beat_unit ? s->beat_unit : 4;
  const DAW_TEMPO_SEG *pt = daw_tempo_map_point(m, tick); /* bars' start */
  const int64_t bar = daw_tempo_seg_bar(pt);
  const int64_t rel = tick - pt->tick;
  t->bar_beat = (double)(pt->tick + (rel < 0 ? 0 : rel / bar * bar)) / DAW_PPQN;
  t->looping = 0;
  t->loop_start = t->loop_end = 0;
  t->recording = 0;
  t->tempo = m;
  t->key_root = t->key_scale = 0;
}

static void meter(float *m, const float *src, size_t n, float gl, float gr) {
  float pl = m[DAW_METER_PEAK_L], pr = m[DAW_METER_PEAK_R];
  float sl = 0.0f, sr = 0.0f;
  for (size_t k = 0; k < n; k += 2) {
    float l = src[k] * gl, r = src[k + 1] * gr;
    pl = fabsf(l) > pl ? fabsf(l) : pl;
    pr = fabsf(r) > pr ? fabsf(r) : pr;
    sl += l * l;
    sr += r * r;
  }
  m[DAW_METER_PEAK_L] = pl;
  m[DAW_METER_PEAK_R] = pr;
  m[DAW_METER_SQ_L] += sl;
  m[DAW_METER_SQ_R] += sr;
}

const float *daw_plan_meters(const DAW_PLAN *pl, size_t *n) {
  *n = pl->n_meters;
  return pl->meters;
}

const float *daw_plan_input_meters(const DAW_PLAN *pl, size_t *n) {
  *n = pl->n_in_meters;
  return pl->in_meters;
}

void daw_plan_inputs(DAW_PLAN *pl, const float *const *in) {
  for (int k = 0; k < DAW_PLAN_INPUTS; k++) {
    pl->in[k] = in ? in[k] : NULL;
  }
}

/* an audio track's input into dst (interleaved stereo: a mono input on
 * both sides), its peaks onto its meter; whether it's heard */
static int audio_input(DAW_PLAN *pl, const AUDIO *a, float *dst,
                       uint32_t frames, const DAW_TRANSPORT *tr) {
  if (a->slot[0] < 0) {
    return 0;
  }
  const float *l = pl->in[a->slot[0]];
  const float *r = a->slot[1] >= 0 ? pl->in[a->slot[1]] : l;
  float *m = pl->in_meters + (size_t)a->track * 2;
  float pk[2] = {m[0], m[1]};
  for (uint32_t k = 0; k < frames; k++) {
    float x = l ? fabsf(l[k]) : 0.0f, y = r ? fabsf(r[k]) : 0.0f;
    pk[0] = x > pk[0] ? x : pk[0];
    pk[1] = y > pk[1] ? y : pk[1];
  }
  m[0] = pk[0];
  m[1] = pk[1];
  const int hear = a->monitor == DAW_MONITOR_IN ||
                   (a->monitor == DAW_MONITOR_AUTO && a->arm &&
                    (!tr->playing || tr->recording));
  if (hear) {
    for (uint32_t k = 0; k < frames; k++) {
      dst[2 * k] = l ? l[k] : 0.0f;
      dst[2 * k + 1] = r ? r[k] : 0.0f;
    }
  }
  return hear;
}

void daw_plan_meters_reset(DAW_PLAN *pl) {
  memset(pl->meters, 0, pl->n_meters * DAW_METER_VALUES * sizeof(float));
  memset(pl->in_meters, 0, pl->n_in_meters * 2 * sizeof(float));
}

/* ev at offset into an instance's queue, after those at or before it (a
 * MIDI effect's notes come in later in the block than the live ones) */
static void queue_note(DAW_PLAN *pl, uint32_t inst, uint32_t offset,
                       DAW_NOTE_EVENT ev) {
  INST *in = &pl->inst[inst];
  if (in->n_notes == NOTE_QUEUE) {
    pl->dropped++;
    return;
  }
  uint32_t k = in->n_notes++;
  while (k > 0 && in->notes[k - 1].offset > offset) {
    in->notes[k] = in->notes[k - 1];
    k--;
  }
  in->notes[k] = (DAW_NOTE_AT){offset, ev};
}

/* a note on in t's pad: the other pads of its choke group stopped */
static void choke(DAW_PLAN *pl, const TARGET *t, uint32_t offset) {
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *u = &pl->targets[i];
    if (u->track == t->track && u->rack == t->rack && u->choke == t->choke &&
        u->pad != t->pad) {
      queue_note(pl, u->inst, offset,
                 (DAW_NOTE_EVENT){DAW_NOTE_CHOKE, 0, 0.0f});
    }
  }
}

/* ev at offset to what hears `from` on track (TARGET's: 0 the track's own
 * notes, k + 1 the MIDI effect nodes[k]'s) -- MIDI effects, then
 * instruments -- through their zones */
static void deliver(DAW_PLAN *pl, size_t track, uint32_t from, uint32_t offset,
                    const DAW_NOTE_EVENT *ev) {
  for (int k = 0; k < 3; k++) {
    const int node = k < 2; /* the nodes, their links, the instruments */
    const TARGET *list = k == 0 ? pl->nodes : k == 1 ? pl->links : pl->targets;
    const size_t n = k == 0   ? pl->n_nodes
                     : k == 1 ? pl->n_links
                              : pl->n_targets;
    for (size_t i = 0; i < n; i++) {
      const TARGET *t = &list[i];
      if (t->track != track || t->from != from || ev->pitch < t->key_lo ||
          ev->pitch > t->key_hi) {
        continue;
      }
      if (ev->on && t->gate && !pl->chains[t->gate - 1].on) {
        continue; /* a MIDI rack's chain not heard: no note ons out */
      }
      /* an off goes wherever its key could have gone: the voice knows
       * whether it holds that note */
      if (ev->on && (ev->velocity < t->vel_lo || ev->velocity > t->vel_hi)) {
        continue;
      }
      if (!node && ev->on == 1 && t->choke) {
        choke(pl, t, offset);
      }
      DAW_NOTE_EVENT e = *ev;
      if (t->play >= 0) {
        e.pitch = (uint8_t)t->play;
      }
      queue_note(pl, t->inst, offset, e);
    }
  }
  for (size_t i = 0; ev->on != DAW_NOTE_CHOKE && i < pl->n_ears; i++) {
    const EAR *e = &pl->ears[i];
    if (e->rack < 0 || e->track != track || e->from != from ||
        ev->pitch < e->key_lo || ev->pitch > e->key_hi ||
        (ev->on && (ev->velocity < e->vel_lo || ev->velocity > e->vel_hi))) {
      continue;
    }
    RACK *r = &pl->racks[e->rack];
    if (r->n_heard == NOTE_QUEUE) {
      pl->dropped++;
      continue;
    }
    r->heard[r->n_heard++] = (DAW_NOTE_AT){offset, *ev};
  }
}

void daw_plan_note(DAW_PLAN *pl, size_t track, const DAW_NOTE_EVENT *ev) {
  deliver(pl, track, 0, 0, ev);
}

void daw_plan_note_at(DAW_PLAN *pl, size_t track, uint32_t offset,
                      const DAW_NOTE_EVENT *ev) {
  deliver(pl, track, 0, offset, ev);
}

/* the MIDI effects (d11), in order: each one's notes in, what it gives
 * handed on at its offsets to what hears it -- before any audio, so the
 * instruments have them this process */
static void midi_stage(DAW_PLAN *pl, uint32_t frames,
                       const DAW_TRANSPORT *transport) {
  for (size_t k = 0; k < pl->n_nodes; k++) {
    const size_t track = pl->nodes[k].track;
    INST *in = &pl->inst[pl->nodes[k].inst];
    DAW_NOTES out = {pl->node_out, 0, NOTE_QUEUE};
    const DAW_PROCESS pr = {.frames = frames,
                            .notes = in->notes,
                            .n_notes = in->n_notes,
                            .params = in->params,
                            .n_params = in->n_params,
                            .transport = transport,
                            .notes_out = &out};
#ifdef DAW_PROFILE
    const uint64_t t0 = daw_prof_now();
    in->type->process(in->st, &pr);
    const uint64_t took = daw_prof_now() - t0;
    in->prof.ns += took;
    in->prof.calls++;
    pl->prof_inner += took;
#else
    in->type->process(in->st, &pr);
#endif
    in->n_notes = in->n_params = 0;
    for (uint32_t j = 0; j < out.n; j++) {
      deliver(pl, track, (uint32_t)k + 1, out.at[j].offset, &out.at[j].ev);
    }
  }
}

void daw_plan_cue(DAW_PLAN *pl, const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < pl->n_audio; i++) {
    const AUDIO *a = &pl->audio[i];
    daw_clips_cue(a->st, a->regions, a->n, transport);
  }
}

/* the faders gliding: this process's gains frame by frame */
/* lane a's value at frame, given at offset of this process (d5c): a
 * device's parameter queued there, a fader's move kept for glide() in
 * offset order (the first time jumping: the song starts where its lanes
 * are) */
static void automate_at(DAW_PLAN *pl, AUTO *a, int64_t frame, uint32_t offset) {
  const double n =
      daw_env_at_frames(a->frame, a->value, a->curve, a->n, frame - a->shift);
  const float v = daw_param_from_norm(a->info, n);
  if (n < 0.0 || (a->given && v == a->last)) {
    return;
  }
  const int first = !a->given;
  a->last = v;
  a->given = 1;
  if (!a->mixer) {
    param_at(pl, a->device, a->param, v, offset);
    return;
  }
  if (pl->n_gev == pl->cap_gev) {
    return;
  }
  size_t k = pl->n_gev++;
  while (k > 0 && pl->gev[k - 1].offset > offset) {
    pl->gev[k] = pl->gev[k - 1];
    k--;
  }
  pl->gev[k] = (GAIN_EV){a->gain - 1, a->param, offset, v, first};
  pl->gains[a->gain - 1].moved = 1;
}

/* the automation lanes over this process: each read at every control
 * period of its own timeline (DAW_FX_STEP from the song's start, its
 * shift back: a late track's lane on its frames as drawn), so a render's
 * bits don't hang on where its blocks cut -- and at the start too after
 * a jump (a seek, a loop, the first process) */
static void automate(DAW_PLAN *pl, int64_t frame, uint32_t frames) {
  pl->n_gev = 0;
  if (!pl->n_autos) {
    return;
  }
  const int jump = frame != pl->auto_next;
  pl->auto_next = frame + frames;
  for (size_t i = 0; i < pl->n_autos; i++) {
    AUTO *a = &pl->autos[i];
    int64_t t = frame;
    if (jump) {
      automate_at(pl, a, frame, 0);
      t++;
    }
    /* the lane's first period at or after t (frames may be negative: a
     * pre-roll) */
    const int64_t r = (t - a->shift) % DAW_FX_STEP;
    t += r == 0 ? 0 : (r > 0 ? DAW_FX_STEP - r : -r);
    for (; t < frame + frames; t += DAW_FX_STEP) {
      automate_at(pl, a, t, (uint32_t)(t - frame));
    }
  }
}

/* a modulators' tick (d13) at offset: each rack's modulators a period
 * on, then every modulated parameter's value given where it moved --
 * the racks' first (a macro fanning out at offset onto what it maps,
 * modulated or not), then the instances' */
static void mod_tick(DAW_PLAN *pl, uint32_t offset,
                     const DAW_TRANSPORT *transport) {
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    if (!r->mods) {
      continue;
    }
    /* the notes it heard by now, in the order heard (d13b) */
    uint32_t left = 0;
    for (uint32_t j = 0; j < r->n_heard; j++) {
      if (r->heard[j].offset <= offset) {
        daw_mods_note(r->mods, r->now, r->heard[j].ev.on);
      } else {
        r->heard[left++] = r->heard[j];
      }
    }
    r->n_heard = left;
    daw_mods_tick(r->mods, r->now, transport->bpm, transport->rate);
  }
  for (size_t k = 0; k < pl->n_modts; k++) {
    MODT *t = &pl->modts[k];
    double n = daw_param_to_norm(t->info, t->base);
    for (uint32_t j = t->r0; j < t->r0 + t->n_r; j++) {
      const MODR *m = &pl->modr[j];
      n += (double)m->depth * pl->racks[m->rack].mods->m[m->mod].value;
    }
    n = n < 0.0 ? 0.0 : n > 1.0 ? 1.0 : n;
    const float v = daw_param_clamp(t->info, daw_param_from_norm(t->info, n));
    if (!t->dirty && v == t->sent) {
      continue;
    }
    t->sent = v;
    t->dirty = 0;
    if (t->to_rack) {
      rack_move(pl, t->target, t->param, v, offset, 1);
    } else {
      put_at(pl, &pl->inst[t->target], t->param, v, offset);
    }
  }
}

/* what the screen reads of them, once a process: each modulated
 * parameter's value, each rack's modulators' */
static void publish(DAW_PLAN *pl) {
  for (size_t k = 0; k < pl->n_modts; k++) {
    atomic_store_explicit(&pl->shown[k], bits_of(pl->modts[k].sent),
                          memory_order_relaxed);
  }
  _Atomic uint32_t *r0 = pl->shown + pl->n_modts;
  for (size_t i = 0; i < pl->n_racks; i++) {
    const DAW_MODS *m = pl->racks[i].mods;
    for (int k = 0; m && k < DAW_RACK_MODS; k++) {
      _Atomic uint32_t *at = r0 + 2 * (DAW_RACK_MODS * i + (size_t)k);
      atomic_store_explicit(at, bits_of(m->m[k].value), memory_order_relaxed);
      atomic_store_explicit(
          at + 1, bits_of((float)((double)m->m[k].phase / 4294967296.0)),
          memory_order_relaxed);
    }
  }
}

/* the modulators' ticks in this process's frames (d13), on the clock
 * kept from plan to plan */
static void modulate(DAW_PLAN *pl, uint32_t frames,
                     const DAW_TRANSPORT *transport) {
  if (!pl->clock) {
    return;
  }
  uint32_t pos = pl->clock->until;
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    if (r->mods) {
      daw_mods_block(r->mods, r->now, transport, frames, pos);
    }
  }
  for (; pos < frames; pos += DAW_MOD_CR) {
    mod_tick(pl, pos, transport);
  }
  pl->clock->until = pos - frames;
  /* the notes past the last tick: the next process's first */
  for (size_t i = 0; i < pl->n_racks; i++) {
    RACK *r = &pl->racks[i];
    for (uint32_t j = 0; r->heard && j < r->n_heard; j++) {
      r->heard[j].offset =
          r->heard[j].offset > frames ? r->heard[j].offset - frames : 0;
    }
  }
  publish(pl);
}

/* a lane's move of g (GAIN_EV) */
static void gain_move(GAIN *g, const GAIN_EV *e) {
  if (e->param >= DAW_MIXER_SEND) {
    g->level = daw_mixer_db_gain(e->v);
  } else if (e->param == DAW_MIXER_VOLUME) {
    g->volume = daw_mixer_db_gain(e->v);
  } else {
    g->pan = e->v;
  }
  gain_set(g, e->first);
}

static void glide_span(GAIN *g, uint32_t from, uint32_t to) {
  udsp_smooth_render(&g->l, g->ramp + from, to - from);
  udsp_smooth_render(&g->r, g->ramp + DAW_MAX_BLOCK + from, to - from);
}

static void glide(DAW_PLAN *pl, uint32_t frames) {
  for (size_t i = 0; i < pl->n_gains; i++) {
    GAIN *g = &pl->gains[i];
    if (!g->moved) {
      g->moving = !udsp_smooth_settled(&g->l) || !udsp_smooth_settled(&g->r);
      if (g->moving) {
        glide_span(g, 0, frames);
      }
      continue;
    }
    /* moved by a lane: the ramp in spans, each move where it falls */
    g->moved = 0;
    g->moving = 1;
    uint32_t at = 0;
    for (size_t e = 0; e < pl->n_gev; e++) {
      const GAIN_EV *ev = &pl->gev[e];
      if (ev->gain == i) {
        glide_span(g, at, ev->offset);
        at = ev->offset;
        gain_move(g, ev);
      }
    }
    glide_span(g, at, frames);
  }
}

/* g's gains frame by frame: its ramp gliding, else its value */
static float gain_at(const GAIN *g, int right, uint32_t k) {
  return g->moving ? g->ramp[right * DAW_MAX_BLOCK + k]
                   : (right ? g->r.value : g->l.value);
}

/* the gains an op takes frame by frame while one of its own glides (two:
 * their products, in ramp2), else NULL */
static const float *op_ramp(const SCRATCH *sc, const GAIN *g, const GAIN *g2,
                            uint32_t frames) {
  if (!(g && g->moving) && !(g2 && g2->moving)) {
    return NULL;
  }
  if (!g2) {
    return g->ramp;
  }
  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t k = 0; k < frames; k++) {
      sc->ramp2[ch * DAW_MAX_BLOCK + k] =
          gain_at(g, ch, k) * gain_at(g2, ch, k);
    }
  }
  return sc->ramp2;
}

/* dst (+)= src through gains frame by frame (ramp: left, then right at
 * DAW_MAX_BLOCK; src == dst: in place) */
static void ramp_gains(float *dst, const float *src, uint32_t frames,
                       const float *ramp, int add) {
  const float *l = ramp, *r = ramp + DAW_MAX_BLOCK;
  for (uint32_t k = 0; k < frames; k++) {
    const float a = src[2 * k] * l[k], b = src[2 * k + 1] * r[k];
    dst[2 * k] = add ? dst[2 * k] + a : a;
    dst[2 * k + 1] = add ? dst[2 * k + 1] + b : b;
  }
}

int daw_plan_mixer(DAW_PLAN *pl, uint32_t track_id, float volume, float pan) {
  GAIN *g = gain_find(pl, track_id, 0, 0, 0);
  if (!g) {
    return 0;
  }
  g->volume = volume;
  g->pan = pan;
  gain_set(g, 0);
  return 1;
}

int daw_plan_track(DAW_PLAN *pl, uint32_t track_id, int mute, int solo) {
  for (size_t i = 0; i < pl->n_heard; i++) {
    if (pl->heard[i].id == track_id) {
      pl->heard[i].mute = (uint8_t)!!mute;
      pl->heard[i].solo = (uint8_t)!!solo;
      tracks_heard(pl);
      return 1;
    }
  }
  return 0;
}

int daw_plan_chain(DAW_PLAN *pl, uint32_t rack_id, uint32_t index,
                   const DAW_PLAN_CHAIN *c) {
  CHAIN_HEARD *h = chain_find(pl, rack_id, index);
  if (!h) {
    return 0;
  }
  h->mute = (uint8_t)!!c->mute;
  h->solo = (uint8_t)!!c->solo;
  GAIN *g = gain_find(pl, 0, rack_id, index, 0);
  if (g) {
    g->volume = c->volume;
    g->pan = c->pan;
    gain_set(g, 0);
  }
  const RACK *r = find_rack(pl, rack_id);
  chains_heard(pl, rack_id, r ? r->live[DAW_RACK_SELECTOR] : 0.0f);
  return 1;
}

int daw_plan_chain_send(DAW_PLAN *pl, uint32_t rack_id, uint32_t index,
                        uint32_t k, float gain) {
  GAIN *g = gain_find(pl, 0, rack_id, index, 1 + k);
  if (!g) {
    return 0;
  }
  g->level = gain;
  gain_set(g, 0);
  return 1;
}

void daw_plan_stems(DAW_PLAN *pl, float *const *stems, size_t n) {
  pl->stems = stems;
  pl->n_stems = stems ? n : 0;
}

void daw_plan_stems_raw(DAW_PLAN *pl, int raw) { pl->stems_raw = raw; }

int daw_plan_send(DAW_PLAN *pl, uint32_t track_id, uint32_t k, float gain) {
  GAIN *g = gain_find(pl, track_id, 0, 0, 1 + k);
  if (!g) {
    return 0;
  }
  g->level = gain;
  gain_set(g, 0);
  return 1;
}

/* buf's frames through d in place: each comes out d->n frames later */
static void delay_run(DELAY *d, float *buf, uint32_t frames) {
  DELAY_ST *st = d->st;
  uint32_t pos = st->pos;
  for (uint32_t k = 0; k < frames; k++) {
    float *r = st->ring + (size_t)pos * 2;
    const float l = buf[2 * k], rr = buf[2 * k + 1];
    buf[2 * k] = r[0];
    buf[2 * k + 1] = r[1];
    r[0] = l;
    r[1] = rr;
    pos = pos + 1 == d->n ? 0 : pos + 1;
  }
  st->pos = pos;
}

int64_t daw_plan_latency(const DAW_PLAN *pl) { return pl->latency; }

int daw_plan_latency_moved(DAW_PLAN *pl) {
  return pl && atomic_load_explicit(&pl->moved, memory_order_relaxed);
}

uint32_t daw_plan_device_latency(DAW_PLAN *pl, uint32_t device_id) {
  INST *in = pl ? find(pl, device_id) : NULL;
  return in ? atomic_load_explicit(&in->now, memory_order_relaxed) : 0;
}

int64_t daw_plan_track_latency(const DAW_PLAN *pl, uint32_t track_id) {
  for (size_t i = 0; pl && i < pl->n_heard; i++) {
    if (pl->heard[i].id == track_id) {
      return pl->heard[i].own;
    }
  }
  return 0;
}

size_t daw_plan_delays(const DAW_PLAN *pl) { return pl->n_delays; }

void daw_plan_sleep(DAW_PLAN *pl, float db) {
  pl->sleep = db < 0.0f ? daw_fx_db(db) : 0.0f;
}

/* the loudest of an instance's inputs this block */
static float inputs_peak(const INST *in, const float *io, uint32_t frames) {
  float peak = udsp_analyze_peak(io, (size_t)frames * 2);
  for (uint32_t k = 0; k < in->n_in; k++) {
    if (in->in[k].data != io) {
      const float p = udsp_analyze_peak(in->in[k].data, (size_t)frames * 2);
      peak = p > peak ? p : peak;
    }
  }
  return peak;
}

/* asleep (daw_plan_sleep), whether it stays so this block: its inputs
 * still under the threshold and nothing queued for it -- something
 * queued wakes it for the block, its inputs still counted quiet */
static int stays_asleep(const DAW_PLAN *pl, INST *in, float peak) {
  if (peak >= pl->sleep) {
    in->asleep = 0;
    in->quiet = 0;
    return 0;
  }
  if (in->n_notes || in->n_params) {
    in->asleep = 0;
    return 0;
  }
  return 1;
}

/* awake, after its process: asleep once its inputs have been quiet for
 * its tail (and its latency: what it holds back), and its output too */
static void maybe_sleep(const DAW_PLAN *pl, INST *in, float peak,
                        const float *io, uint32_t frames, uint32_t rate) {
  if (peak >= pl->sleep) {
    in->quiet = 0;
    return;
  }
  in->quiet = in->quiet > UINT32_MAX - frames ? UINT32_MAX : in->quiet + frames;
  /* no tail said: a second, for what may ring without saying */
  const uint64_t wait =
      (uint64_t)(in->type->tail ? in->type->tail(in->st) : rate) + in->latency;
  if (in->quiet >= wait &&
      udsp_analyze_peak(io, (size_t)frames * 2) < pl->sleep) {
    in->asleep = 1;
  }
}

/* an instance's process up to its type's own: its buses, asleep or not;
 * 0 when it stays asleep (nothing to run) */
static int run_begin(DAW_PLAN *pl, const SCRATCH *sc, INST *in, float *io,
                     uint32_t frames, const DAW_TRANSPORT *transport,
                     int may_sleep, PARK *pk) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  for (uint32_t k = 0; k < in->n_in; k++) {
    const uint32_t b = in->in_buf[k];
    in->in[k].data = b == BUF_MAIN ? io : pl->bufs + b * stride;
  }
  pk->sleeps =
      may_sleep && pl->sleep > 0.0f && in->type->role == DAW_ROLE_EFFECT;
  pk->peak = pk->sleeps ? inputs_peak(in, io, frames) : 0.0f;
  if (pk->sleeps && in->asleep && stays_asleep(pl, in, pk->peak)) {
    if (in->type->idle) {
      in->type->idle(in->st, frames);
    }
    memset(io, 0, (size_t)frames * 2 * sizeof(float));
    return 0;
  }
  for (uint32_t k = 0; k < in->n_out; k++) {
    in->out[k].data = k == 0 ? io : sc->discard;
  }
  pk->pr = (DAW_PROCESS){io,         frames,       in->notes, in->n_notes,
                         in->params, in->n_params, transport, in->in,
                         in->n_in,   in->out,      in->n_out, NULL};
  return 1;
}

/* and after it */
static void run_end(DAW_PLAN *pl, INST *in, const PARK *pk) {
  if (pk->sleeps) {
    maybe_sleep(pl, in, pk->peak, pk->pr.io, pk->pr.frames,
                pk->pr.transport->rate);
  }
  in->n_notes = in->n_params = 0;
  /* its latency moved (a lookahead switched, a plugin's restart): the UI
   * builds the plan again (d9c) */
  if (in->type->latency) {
    const uint32_t l = in->type->latency(in->st);
    if (l != atomic_load_explicit(&in->now, memory_order_relaxed)) {
      atomic_store_explicit(&in->now, l, memory_order_relaxed);
      atomic_store_explicit(&pl->moved, 1, memory_order_relaxed);
    }
  }
}

/* an instance's process over io, its buses' buffers put in; one that
 * may sleep (daw_plan_sleep: an effect on its chain's path, not a band
 * split's, whose bands are its state) skipped while asleep */
static void run(DAW_PLAN *pl, const SCRATCH *sc, INST *in, float *io,
                uint32_t frames, const DAW_TRANSPORT *transport,
                int may_sleep) {
  PARK pk;
  if (!run_begin(pl, sc, in, io, frames, transport, may_sleep, &pk)) {
    return;
  }
#ifdef DAW_PROFILE
  const uint64_t t0 = daw_prof_now();
  in->type->process(in->st, &pk.pr);
  pl->prof_inner = daw_prof_now() - t0;
  in->prof.ns += pl->prof_inner;
  in->prof.calls++;
#else
  in->type->process(in->st, &pk.pr);
#endif
  run_end(pl, in, &pk);
}

/* an effect rack's chain's part of its input (d10d): a band (the split
 * run once, at the first), the mid or the side in both channels, the
 * left or the right in both */
static void split(DAW_PLAN *pl, const SCRATCH *sc, const OP *op, float *dst,
                  const float *src, uint32_t frames,
                  const DAW_TRANSPORT *transport) {
  const size_t n = (size_t)frames * 2;
  switch (op->split) {
  case DAW_RACK_BANDS: {
    INST *in = &pl->inst[op->inst];
    if (op->part == 0) { /* daw.bands reads io, leaving it */
      run(pl, sc, in, (float *)src, frames, transport, 0);
    }
    memcpy(dst, daw_bands_out(in->st, op->part), n * sizeof(float));
    break;
  }
  case DAW_RACK_MID_SIDE:
    for (size_t k = 0; k < n; k += 2) {
      const float l = src[k], r = src[k + 1];
      dst[k] = dst[k + 1] = 0.5f * (op->part ? l - r : l + r);
    }
    break;
  default: /* DAW_RACK_LEFT_RIGHT */
    for (size_t k = 0; k < n; k += 2) {
      dst[k] = dst[k + 1] = src[k + op->part];
    }
    break;
  }
}

#ifdef DAW_PROFILE
static const DAW_PROF_PHASE PROF_OF[] = {
    [OP_CLEAR] = DAW_PROF_CLEAR, [OP_COPY] = DAW_PROF_COPY,
    [OP_MIX] = DAW_PROF_MIX,     [OP_SCALE] = DAW_PROF_SCALE,
    [OP_METER] = DAW_PROF_METER, [OP_AUDIO] = DAW_PROF_AUDIO,
    [OP_STEM] = DAW_PROF_STEM,   [OP_DELAY] = DAW_PROF_DELAY,
    [OP_SPLIT] = DAW_PROF_SPLIT};
#endif

int daw_plan_profile(const DAW_PLAN *pl, DAW_PROF_COUNT *phases) {
#ifdef DAW_PROFILE
  memcpy(phases, pl->prof, sizeof pl->prof);
  return 1;
#else
  (void)pl;
  memset(phases, 0, DAW_PROF_PHASES * sizeof(*phases));
  return 0;
#endif
}

int daw_plan_profile_inst(const DAW_PLAN *pl, size_t i, DAW_PROF_COUNT *c) {
#ifdef DAW_PROFILE
  *c = pl->inst[i].prof;
  return 1;
#else
  (void)pl;
  (void)i;
  c->ns = c->calls = 0;
  return 0;
#endif
}

/* op i, on the thread whose scratch sc is */
static void op_run(DAW_PLAN *pl, const SCRATCH *sc, size_t i, uint32_t frames,
                   const DAW_TRANSPORT *transport) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  const OP *op = &pl->ops[i];
#ifdef DAW_PROFILE
  const uint64_t op_t0 = daw_prof_now();
  pl->prof_inner = 0;
#endif
  float *dst = pl->bufs + op->dst * stride;
  const float *src = pl->bufs + op->src * stride;
  const GAIN *g = op->gain ? &pl->gains[op->gain - 1] : NULL;
  const GAIN *g2 = op->gain2 ? &pl->gains[op->gain2 - 1] : NULL;
  /* a fader's gains as they are now (gliding: where this process ends;
   * the send's too) */
  float gl = g ? g->l.value : op->gl, gr = g ? g->r.value : op->gr;
  if (g2) {
    gl *= g2->l.value;
    gr *= g2->r.value;
  }
  const float *ramp =
      op->kind == OP_MIX || op->kind == OP_SCALE || op->kind == OP_STEM
          ? op_ramp(sc, g, g2, frames)
          : NULL;
  switch (op->kind) {
  case OP_CLEAR:
    memset(dst, 0, n * sizeof(float));
    break;
  case OP_COPY:
    memcpy(dst, src, n * sizeof(float));
    break;
  case OP_DEVICE:
    run(pl, sc, &pl->inst[op->inst], dst, frames, transport, 1);
    break;
  case OP_SPLIT:
    split(pl, sc, op, dst, src, frames, transport);
    break;
  case OP_MIX:
    if (!ramp && gl == 0.0f && gr == 0.0f) {
      /* a send off, a track not heard (d9a): nothing to add -- mix_silent
       * says the same before the ops (p2) */
      break;
    }
    if (ramp) {
      ramp_gains(dst, src, frames, ramp, 1);
    } else if (gl == gr) {
      udsp_mix_add(dst, src, n, gl);
    } else {
      for (size_t k = 0; k < n; k += 2) {
        dst[k] += src[k] * gl;
        dst[k + 1] += src[k + 1] * gr;
      }
    }
    break;
  case OP_SCALE:
    if (ramp) {
      ramp_gains(dst, dst, frames, ramp, 0);
    } else {
      udsp_gain_stereo(dst, frames, gl, gr);
    }
    break;
  case OP_METER:
    meter(pl->meters + (size_t)op->inst * DAW_METER_VALUES, src, n, gl, gr);
    break;
  case OP_STEM: {
    /* what the track gives its group or the master, into its stem --
     * delayed to the master's latency (d9b), its delay run whether a
     * stem's wanted or not */
    float *to = op->inst < pl->n_stems ? pl->stems[op->inst] : NULL;
    if (op->delay) {
      memcpy(sc->stem_buf, src, n * sizeof(float));
      delay_run(&pl->delays[op->delay - 1], sc->stem_buf, frames);
      src = sc->stem_buf;
    }
    if (to && pl->stems_raw) { /* a freeze's: what its devices gave */
      for (size_t k = 0; k < n; k++) {
        to[k] += src[k];
      }
      break;
    }
    if (!to || (!ramp && gl == 0.0f && gr == 0.0f)) {
      break;
    }
    if (ramp) {
      ramp_gains(to, src, frames, ramp, 1);
    } else {
      for (size_t k = 0; k < n; k += 2) {
        to[k] += src[k] * gl;
        to[k + 1] += src[k + 1] * gr;
      }
    }
    break;
  }
  case OP_DELAY:
    delay_run(&pl->delays[op->inst], dst, frames);
    break;
  case OP_AUDIO: {
    /* the clips go on underneath a monitored input (their streaming
     * kept up, ready when it stops being heard) */
    const AUDIO *a = &pl->audio[op->inst];
    daw_clips_process(a->st, a->regions, a->n, dst, frames, transport);
    audio_input(pl, a, dst, frames, transport);
    break;
  }
  }
#ifdef DAW_PROFILE
  const uint64_t op_t1 = daw_prof_now();
  pl->prof_op[i] = op_t1 - op_t0;
  if (op->kind != OP_DEVICE) {
    DAW_PROF_COUNT *c = &pl->prof[PROF_OF[op->kind]];
    c->ns += op_t1 - op_t0 - pl->prof_inner;
    c->calls++;
  }
#endif
}

/* an OP_MIX adding nothing this process: its gains at 0, none gliding
 * (op_run's own test, made before the ops: what it's freed of waiting
 * for its source by) */
static int mix_silent(const DAW_PLAN *pl, const OP *op) {
  const GAIN *g = op->gain ? &pl->gains[op->gain - 1] : NULL;
  const GAIN *g2 = op->gain2 ? &pl->gains[op->gain2 - 1] : NULL;
  if ((g && g->moving) || (g2 && g2->moving)) {
    return 0;
  }
  float gl = g ? g->l.value : op->gl, gr = g ? g->r.value : op->gr;
  if (g2) {
    gl *= g2->l.value;
    gr *= g2->r.value;
  }
  return gl == 0.0f && gr == 0.0f;
}

/* --- the ops on a pool's threads (p2) ------------------------------------
 * Each task's waits counted down as the tasks it waits for end; the one
 * that ends a task goes on with the costliest it made ready (no queue,
 * its buffers warm) and queues the others, which any thread takes. The
 * queue: a ticket each (tail), taken in order (head), a slot holding the
 * process's gen with the task so a taker knows it's been written. */

/* the threads asleep on the bell woken (p4): Dekker's pair with
 * idle_sleep's, seq_cst */
static void ring(DAW_PLAN *pl) {
  if (pl->n_async) {
    atomic_fetch_add(&pl->bell, 1);
    if (atomic_load(&pl->idlers)) {
      daw_pool_ring(&pl->bell);
    }
  }
}

static void push(DAW_PLAN *pl, uint32_t t) {
  const uint32_t at =
      atomic_fetch_add_explicit(&pl->tail, 1, memory_order_relaxed);
  atomic_store_explicit(&pl->slots[at], (uint64_t)pl->gen << 32 | t,
                        memory_order_release);
  ring(pl);
}

/* nothing to take for a while: asleep until a push or the end */
static void idle_sleep(DAW_PLAN *pl) {
  const uint32_t b = atomic_load(&pl->bell);
  atomic_fetch_add(&pl->idlers, 1);
  if (atomic_load(&pl->head) == atomic_load(&pl->tail) &&
      atomic_load(&pl->done) != pl->n_tasks) {
    daw_pool_sleep(&pl->bell, b);
  }
  atomic_fetch_sub(&pl->idlers, 1);
}

static int64_t pop(DAW_PLAN *pl) {
  uint32_t h = atomic_load_explicit(&pl->head, memory_order_relaxed);
  while (h < atomic_load_explicit(&pl->tail, memory_order_relaxed)) {
    if (atomic_compare_exchange_weak_explicit(
            &pl->head, &h, h + 1, memory_order_relaxed, memory_order_relaxed)) {
      uint64_t v;
      while (((v = atomic_load_explicit(&pl->slots[h], memory_order_acquire)) >>
              32) != pl->gen) {
        daw_pool_pause(); /* its ticket's taken, the task not written yet */
      }
      return (int64_t)(uint32_t)v;
    }
  }
  return -1;
}

/* task t's ops from task_ops[from]: -2 when one's parked (a device that
 * runs elsewhere handed its block off, p4: its thread takes other work
 * until the answer), else the costliest task it made ready (-1 none) --
 * the rest queued */
static int64_t task_on(DAW_PLAN *pl, unsigned thread, uint32_t t,
                       uint32_t from) {
  const SCRATCH *sc = &pl->scratch[thread];
  for (uint32_t k = from; k < pl->task_at[t + 1]; k++) {
    const uint32_t i = pl->task_ops[k];
    const OP *op = &pl->ops[i];
    INST *in =
        op->kind == OP_DEVICE && pl->n_async ? &pl->inst[op->inst] : NULL;
    if (!in || !in->type->start) {
      op_run(pl, sc, i, pl->run_frames, pl->run_tr);
      continue;
    }
    PARK *pk = &pl->parks[(size_t)thread * pl->n_async + pl->n_park[thread]];
    if (!run_begin(pl, sc, in, pl->bufs + op->dst * (size_t)DAW_MAX_BLOCK * 2,
                   pl->run_frames, pl->run_tr, 1, pk)) {
      continue;
    }
    if (in->type->start(in->st, &pk->pr)) {
      pk->task = t;
      pk->at = k;
      pl->n_park[thread]++;
      return -2;
    }
    run_end(pl, in, pk);
  }
  int64_t next = -1;
  for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
    const uint32_t o = pl->touts[e];
    if (pl->freed[e] ||
        atomic_fetch_sub_explicit(&pl->left[o], 1, memory_order_acq_rel) != 1) {
      continue;
    }
    if (next < 0) {
      next = o;
    } else if (pl->tprio[o] > pl->tprio[next]) {
      push(pl, (uint32_t)next);
      next = o;
    } else {
      push(pl, o);
    }
  }
  if (atomic_fetch_add_explicit(&pl->done, 1, memory_order_release) + 1 ==
      pl->n_tasks) {
    ring(pl); /* the threads asleep go home */
  }
  return next;
}

/* a parked task of this thread's on: the first whose answer is there,
 * or (waited non-NULL) the oldest, waited for -- the wait's time added
 * to *waited; -3 when none was ready */
static int64_t unpark(DAW_PLAN *pl, unsigned thread, uint64_t *waited) {
  const int wait = waited != NULL;
  PARK *parks = &pl->parks[(size_t)thread * pl->n_async];
  const uint32_t n = pl->n_park[thread];
  uint32_t k = 0;
  if (!wait) {
    while (k < n) {
      const INST *in = &pl->inst[pl->ops[pl->task_ops[parks[k].at]].inst];
      if (in->type->ready(in->st)) {
        break;
      }
      k++;
    }
    if (k == n) {
      return -3;
    }
  }
  const PARK pk = parks[k];
  memmove(&parks[k], &parks[k + 1], (n - k - 1) * sizeof(PARK));
  pl->n_park[thread] = n - 1;
  INST *in = &pl->inst[pl->ops[pl->task_ops[pk.at]].inst];
  const uint64_t t0 = wait ? daw_pool_now() : 0;
  in->type->finish(in->st, &pk.pr);
  if (wait) {
    *waited += daw_pool_now() - t0;
  }
  run_end(pl, in, &pk);
  return task_on(pl, thread, pk.task, pk.at + 1);
}

/* a thread with nothing to take in a plan with plugins: spun this long
 * (ns), then asleep on the bell (p4) */
#define IDLE_SPIN_NS 5000

static void tasks_run(void *arg, unsigned thread) {
  DAW_PLAN *pl = arg;
  int64_t next = -1;
  /* its work: the time here less the waits for a task (a clock read
   * where it starts and ends waiting, not per task) and for a parked
   * one's answer -- the plugin's time, which one thread overlaps as well
   * (the engine's one-thread estimate: daw_plan_cost) */
  const uint64_t in = daw_pool_now();
  uint64_t idle = 0, idle_from = 0;
  pl->n_park[thread] = 0;
  for (;;) {
    /* an answer come first (its task holds the path it's on), then the
     * queue; nothing there, the oldest parked waited for */
    int64_t t = next;
    next = -1;
    if (t < 0 && pl->n_park[thread]) {
      t = unpark(pl, thread, NULL);
      if (t != -3) {
        next = t;
        continue;
      }
      t = -1;
    }
    if (t < 0) {
      t = pop(pl);
    }
    if (t < 0 && pl->n_park[thread]) {
      if (idle_from) {
        idle += daw_pool_now() - idle_from;
        idle_from = 0;
      }
      next = unpark(pl, thread, &idle);
      continue;
    }
    if (t < 0) {
      if (!idle_from) {
        idle_from = daw_pool_now();
      }
      if (atomic_load_explicit(&pl->done, memory_order_acquire) ==
          pl->n_tasks) {
        pl->busy[thread] = idle_from - in - idle;
        return;
      }
      daw_pool_pause();
      if (pl->n_async && daw_pool_now() - idle_from > IDLE_SPIN_NS) {
        idle_sleep(pl);
      }
      continue;
    }
    if (idle_from) {
      idle += daw_pool_now() - idle_from;
      idle_from = 0;
    }
    next = task_on(pl, thread, (uint32_t)t, pl->task_at[t]);
  }
}

static void process_pool(DAW_PLAN *pl, uint32_t frames,
                         const DAW_TRANSPORT *transport) {
  pl->gen++;
  pl->run_frames = frames;
  pl->run_tr = transport;
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    atomic_store_explicit(&pl->left[t], pl->tdeps[t], memory_order_relaxed);
  }
  /* a silent mix doesn't wait for its source (nor is it told) */
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
      pl->freed[e] =
          pl->drop_op[e] && mix_silent(pl, &pl->ops[pl->drop_op[e] - 1]);
      if (pl->freed[e]) {
        atomic_fetch_sub_explicit(&pl->left[pl->touts[e]], 1,
                                  memory_order_relaxed);
      }
    }
  }
  atomic_store_explicit(&pl->head, 0, memory_order_relaxed);
  atomic_store_explicit(&pl->tail, 0, memory_order_relaxed);
  atomic_store_explicit(&pl->done, 0, memory_order_relaxed);
  for (uint32_t t = 0; t < pl->n_tasks; t++) {
    if (!atomic_load_explicit(&pl->left[t], memory_order_relaxed)) {
      push(pl, t);
    }
  }
  const unsigned threads = daw_pool_using(pl->pool);
  for (unsigned k = 0; k < threads; k++) {
    pl->busy[k] = 0; /* a worker that came too late: none */
  }
  const uint64_t t0 = daw_pool_now();
  daw_pool_run(pl->pool, tasks_run, pl);
  pl->cost_wall += daw_pool_now() - t0;
  for (unsigned k = 0; k < threads; k++) {
    pl->cost_work += pl->busy[k];
  }
}

void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames,
                      const DAW_TRANSPORT *given) {
  const size_t stride = (size_t)DAW_MAX_BLOCK * 2;
  const size_t n = (size_t)frames * 2;
  /* the song's key is the plan's (the project's) */
  DAW_TRANSPORT tr = *given;
  tr.key_root = pl->key_root;
  tr.key_scale = pl->key_scale;
  const DAW_TRANSPORT *transport = &tr;
#ifdef DAW_PROFILE
  const uint64_t t_start = daw_prof_now();
  uint64_t t0 = t_start;
  automate(pl, transport->frame, frames);
  daw_prof_add(&pl->prof[DAW_PROF_AUTOMATE], t0);
  t0 = daw_prof_now();
  pl->prof_inner = 0; /* the MIDI effects' own: their instances' */
  midi_stage(pl, frames, transport);
  daw_prof_add(&pl->prof[DAW_PROF_MIDI], t0 + pl->prof_inner);
  t0 = daw_prof_now();
  modulate(pl, frames, transport);
  daw_prof_add(&pl->prof[DAW_PROF_MODULATE], t0);
  t0 = daw_prof_now();
  glide(pl, frames);
  daw_prof_add(&pl->prof[DAW_PROF_GLIDE], t0);
  pl->prof_serial = daw_prof_now() - t_start;
#else
  automate(pl, transport->frame, frames);
  midi_stage(pl, frames, transport);
  /* after the MIDI effects: the notes they give reach the envelopes */
  modulate(pl, frames, transport);
  glide(pl, frames);
#endif
#ifdef DAW_PROFILE
  const int on_tasks = 0; /* profiled: the ops in order */
#else
  /* on threads, or plugins' round trips overlapped (p4) */
  const int on_tasks =
      (pl->pool && daw_pool_using(pl->pool) > 1) || pl->n_async;
#endif
  if (on_tasks) {
    process_pool(pl, frames, transport);
  } else {
    const SCRATCH sc = {pl->ramp2, pl->stem_buf,
                        pl->discard == BUF_NONE
                            ? NULL
                            : pl->bufs + (size_t)pl->discard * stride};
    for (size_t i = 0; i < pl->n_ops; i++) {
      op_run(pl, &sc, i, frames, transport);
    }
  }
  memcpy(out, pl->bufs + pl->master * stride, n * sizeof(float));
#ifdef DAW_PROFILE
  if (pl->hook) {
    pl->hook(pl->hook_user, pl->prof_op, pl->prof_serial);
  }
#endif
}

const uint32_t *daw_plan_op_deps(const DAW_PLAN *pl, size_t i, size_t *n) {
  *n = pl->dep_at[i + 1] - pl->dep_at[i];
  return pl->deps + pl->dep_at[i];
}

int daw_plan_shuffle(DAW_PLAN *pl, uint64_t seed) {
  const size_t n = pl->n_ops;
  uint32_t *left = calloc(n ? n : 1, sizeof(uint32_t));
  uint32_t *out_at = calloc(n + 1, sizeof(uint32_t));
  uint32_t *outs =
      malloc((pl->dep_at[n] ? pl->dep_at[n] : 1) * sizeof(uint32_t));
  uint32_t *ready = malloc((n ? n : 1) * sizeof(uint32_t));
  OP *ops = malloc((n ? n : 1) * sizeof(OP));
  if (!left || !out_at || !outs || !ready || !ops) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);
    return 0;
  }
  /* who waits for each op, then Kahn's order with a random pick */
  for (size_t i = 0; i < n; i++) {
    left[i] = pl->dep_at[i + 1] - pl->dep_at[i];
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      out_at[pl->deps[k] + 1]++;
    }
  }
  for (size_t i = 0; i < n; i++) {
    out_at[i + 1] += out_at[i];
  }
  uint32_t *fill = calloc(n ? n : 1, sizeof(uint32_t));
  if (!fill) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      const uint32_t d = pl->deps[k];
      outs[out_at[d] + fill[d]++] = (uint32_t)i;
    }
  }
  size_t n_ready = 0, done = 0;
  for (size_t i = 0; i < n; i++) {
    if (!left[i]) {
      ready[n_ready++] = (uint32_t)i;
    }
  }
  uint64_t x = seed | 1;
  while (n_ready) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    const size_t pick = (size_t)(x % n_ready);
    const uint32_t i = ready[pick];
    ready[pick] = ready[--n_ready];
    ops[done++] = pl->ops[i];
    for (uint32_t k = out_at[i]; k < out_at[i + 1]; k++) {
      if (!--left[outs[k]]) {
        ready[n_ready++] = outs[k];
      }
    }
  }
  if (done == n) {
    memcpy(pl->ops, ops, n * sizeof(OP));
  }
  free(fill);
  free(left);
  free(out_at);
  free(outs);
  free(ready);
  free(ops);
  return done == n && deps(pl);
}

const char *daw_plan_op(const DAW_PLAN *pl, size_t i, uint32_t *device_id) {
  static const char *const names[] = {
      [OP_CLEAR] = "clear", [OP_COPY] = "copy",   [OP_DEVICE] = "device",
      [OP_MIX] = "mix",     [OP_SCALE] = "scale", [OP_METER] = "meter",
      [OP_AUDIO] = "audio", [OP_STEM] = "stem",   [OP_DELAY] = "delay",
      [OP_SPLIT] = "split"};
  const OP *op = &pl->ops[i];
  *device_id = op->kind == OP_DEVICE ||
                       (op->kind == OP_SPLIT && op->split == DAW_RACK_BANDS)
                   ? pl->inst[op->inst].id
                   : 0;
  return names[op->kind];
}

int daw_plan_profile_hook(DAW_PLAN *pl, DAW_PLAN_PROF_HOOK hook, void *user) {
#ifdef DAW_PROFILE
  pl->hook = hook;
  pl->hook_user = user;
  return 1;
#else
  (void)pl;
  (void)hook;
  (void)user;
  return 0;
#endif
}

size_t daw_plan_ops(const DAW_PLAN *pl) { return pl->n_ops; }
size_t daw_plan_buffers(const DAW_PLAN *pl) { return pl->n_bufs; }
size_t daw_plan_instances(const DAW_PLAN *pl) { return pl->n_inst; }
size_t daw_plan_kept(const DAW_PLAN *pl) { return pl->n_kept; }

void *daw_plan_instance(const DAW_PLAN *pl, size_t i, uint32_t *device_id,
                        const DAW_DEVICE_TYPE **type, const void **data) {
  *device_id = pl->inst[i].id;
  *type = pl->inst[i].type;
  *data = pl->inst[i].data;
  return pl->inst[i].st;
}

const void *daw_plan_state(const DAW_PLAN *pl, uint32_t device_id) {
  for (size_t i = 0; i < pl->n_inst; i++) {
    if (pl->inst[i].id == device_id) {
      return pl->inst[i].st;
    }
  }
  return NULL;
}
