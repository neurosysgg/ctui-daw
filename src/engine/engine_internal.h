#ifndef DAW_ENGINE_INTERNAL_H
#define DAW_ENGINE_INTERNAL_H

/* what engine.c (the realtime side) and engine_ui.c (the UI side: the
 * engine made and freed, its commands sent, its state and meters read)
 * share: the engine itself, the songs and the commands between them */

#include "engine.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adapt.h"
#include "capture.h"
#include "engine/plan/plan.h"
#include "fx/gain.h"
#include "pool.h"
#include "ring.h"
#include "score.h"
#include "seqlock.h"
#include "synth/osc.h"
#include "synth/ramp.h"
#include "synth/sampler.h"

#define CMD_RING 256
#define GARBAGE_RING 64
#define PREVIEW_RING 16
#define PREVIEW_GAIN 0.7f
#define SEEN_RING 512 /* MIDI back to the UI: what a slow UI drops */

/* the metronome: a sine burst falling to nothing in 30 ms, higher on a
 * bar's first beat */
#define CLICK_MS 30
#define CLICK_BAR_MILLIHZ 1500000u
#define CLICK_BEAT_MILLIHZ 1000000u
#define CLICK_GAIN 0.5f

/* the meters' ballistics: a peak falls 20 dB in 1.5 s, the RMS averages
 * over ~300 ms */
#define PEAK_FALL_S 1.5f
#define RMS_S 0.3f

/* a project as the realtime side plays it: everything allocated by the
 * UI side and only read (and its held notes written) by the realtime
 * one */
typedef struct {
  DAW_PLAN *plan;
  /* playing ahead (notes/daw-threads.md "a"): the tracks that
   * can, in a plan of their own the ahead side runs (engine_ahead.c),
   * plan taking their outputs from its slots (NULL: plan alone) -- the
   * slots' frames through ring (ring_frames of them a slot, slot k's at
   * k * ring_frames), the ahead plan's meters a row per record (by its
   * seq, REC_RING rows of meter_n floats); the slots' frames the live
   * side takes */
  DAW_PLAN *ahead;
  float *ring;
  uint32_t ring_frames;
  float *rec_meters;
  size_t meter_n;
  const float **slots;
  DAW_SCORE *score;
  /* by track: the notes sounding, a bit a pitch -- those the live side
   * gave its plan, and the ahead side its */
  uint64_t (*held)[2];
  uint64_t (*held_ahead)[2];
  uint32_t generation;
  _Atomic uint64_t ring_r; /* ring: frames the live side's done with */
} SONG;

/* A block the ahead side rendered (notes/daw-threads.md a2),
 * what the live side replays: the song and frames it's of, where the
 * playhead was (what went into the plans), the transport, what changed
 * before it, and where its slots' frames are in the song's ring (its
 * first at ring_at % ring_frames, contiguous). */
#define REC_RING 256
/* the longest window ahead (a3), the songs' rings sized for it */
#define AHEAD_MAX_MS 200
enum {
  R_ROLLING = 1u << 0,   /* the transport rolling (past a count-in) */
  R_LOOPING = 1u << 1,   /* looping, over loop[] */
  R_METRONOME = 1u << 2, /* the metronome on */
  R_STARTED = 1u << 3,   /* play began before it: heard from its pos */
  R_JUMPED = 1u << 4,    /* the playhead jumped to its pos: a locate, the
                          * loop's wrap */
  R_STOPPED = 1u << 5,   /* the transport stopped before it */
  R_SONG = 1u << 6,      /* the first of its song (its frames may be 0) */
  R_TEMPO = 1u << 7,     /* with R_SONG: the tempo moved, the playhead
                          * onto its beat */
  R_CLICK = 1u << 8,     /* a click starts at its first frame */
  R_CLICK_BAR = 1u << 9, /* a bar's */
  R_PLAYING = 1u << 10,  /* playing (counting in or rolling) */
  R_CHASE = 1u << 11,    /* the notes sounding at its pos start: a jump or
                          * a start into the middle of them */
};
typedef struct {
  SONG *song;
  int64_t pos;
  int64_t loop[2];
  uint64_t seq;
  uint64_t ring_at;
  uint32_t frames, flags;
  uint32_t counting; /* the count-in's beats left (0 none) */
} REC;

typedef enum {
  CMD_SONG,
  CMD_PLAY,
  CMD_STOP,
  CMD_LOCATE,
  CMD_LOOP,
  CMD_METRONOME,
  CMD_NOTE,
  CMD_PARAM,
  CMD_MIDI_LISTEN,
  CMD_PREVIEW,
  CMD_RECORD,
  CMD_MIXER,
  CMD_SEND,
  CMD_TRACK,
  CMD_CHAIN,
  CMD_CHAIN_SEND,
  CMD_THREADS,
  CMD_SYSEX,
} CMD_KIND;

typedef struct {
  CMD_KIND kind;
  /* CMD_MIDI_LISTEN's port | channel << 8 | play << 16 | mpe << 17 |
   * bend << 19 */
  int on;
  SONG *song;
  int64_t a, b;      /* CMD_LOCATE's tick, CMD_LOOP's range */
  uint32_t track_id; /* CMD_NOTE's, CMD_MIXER's; CMD_PARAM's device id;
                      * CMD_CHAIN's and CMD_CHAIN_SEND's rack id */
  uint32_t index;    /* CMD_PARAM's; CMD_SEND's return; a chain's;
                      * CMD_MIDI_LISTEN's listener */
  uint32_t k;        /* CMD_CHAIN_SEND's return; CMD_MIDI_LISTEN's count */
  float value;       /* CMD_PARAM's; CMD_MIXER's and CMD_CHAIN's volume */
  float pan;         /* CMD_MIXER's, CMD_CHAIN's */
  int solo;          /* CMD_TRACK's and CMD_CHAIN's (on: mute) */
  DAW_NOTE_EVENT ev;
  DAW_PREVIEW *preview;
  DAW_CAPTURE *capture;
  struct DAW_POOL *pool;   /* CMD_THREADS' */
  DAW_ENGINE_SYSEX *sysex; /* CMD_SYSEX's */
} CMD;

/* MIDI going out (m4a; engine_midiout.c): a message waiting for its
 * frame on the output's clock, its slot and its device */
#define MOUT_QUEUE 2048
typedef struct {
  uint64_t due;
  uint32_t device;
  uint8_t slot, len, b[3];
  /* a SysEx (m5; len 0): its bytes left to send in sx_pool, from sx_at,
   * whether a piece of it has gone */
  uint32_t sx_at, sx_len;
  uint8_t sx_begun;
} MOUT;

/* the SysEx bytes waiting in the queue (m5): a pool filled as they're
 * queued, emptied once none waits */
#define SX_POOL (1u << 18)

/* a SysEx come in, for the UI (its bytes in sx_seen) */
typedef struct {
  uint32_t len;
  uint8_t port;
} SX_SEEN;

/* a live MIDI note sounding (m3): the port, channel and pitch it came
 * on, the track it plays (its id) and its id there, whether it's heard
 * (else recorded only) and held by its channel's sustain pedal */
#define LIVE_NOTES 256
typedef struct {
  uint32_t track, id;
  uint8_t port, channel, pitch, play, sustained;
} LIVE_NOTE;

/* the ports live MIDI comes on: the unnamed ones' 0, the slots' */
#define LIVE_PORTS (DAW_MIDI_IN_SLOTS + 1)

/* a note a slot's hardware is sounding: whose, and when its on went */
typedef struct {
  uint32_t device; /* 0 none */
  uint64_t due;
} MOUT_HELD;

struct DAW_ENGINE {
  uint32_t rate;
  DAW_RING cmds;    /* CMD, UI -> realtime */
  DAW_RING garbage; /* SONG *, realtime -> UI */
  DAW_RING seen;    /* DAW_MIDI_EVENT, realtime -> UI */
  DAW_RING played;  /* DAW_PREVIEW *, realtime -> UI: to be freed */
  DAW_SEQLOCK state;
  DAW_ENGINE_STATE state_words;
  _Atomic uint32_t meters[DAW_ENGINE_METERS][4];        /* DAW_METER's floats */
  _Atomic uint32_t in_meters[DAW_ENGINE_METERS - 1][2]; /* peaks */

  /* the UI side's */
  const struct DAW_HOST *host; /* the instances' services: streaming */
  struct DAW_POOL *pool;       /* the plans' threads */
  SONG *latest; /* the last song installed (prev for the next plan) */
  uint32_t generation;
  uint32_t retired; /* the newest song freed (every older one is too) */
  int ahead_on;     /* daw_engine_set_ahead's: songs split */
  void (*thread_start)(void); /* the ahead thread's first */
  uint32_t ui_keep; /* daw_engine_keep_live's: kept live in the songs */

  /* The ahead side's (engine_ahead.c): the transport's master. It takes
   * the transport's commands (forwarded by the live side, in), keeps the
   * song position, the score's cursor and the cuts, renders the ahead
   * plan and hands each block to the live side as a record (recs). On
   * the realtime thread before the live side each cycle for now (W = 0:
   * notes/daw-threads.md a2) */
  struct {
    DAW_RING in; /* CMD: what the live side forwards */
    SONG *song;  /* the song it renders (the live side's may be older) */
    int64_t pos; /* frames: what goes into the plans */
    size_t next; /* the score's next event */
    int playing, looping, metronome;
    int64_t loop_tick[2], loop_frame[2];
    int64_t next_click;
    /* the count-in: frames into it and its length (0: none going), a
     * beat's frames, beats a bar */
    int64_t count_at, count_len, count_beat;
    uint32_t count_bar;
    int64_t latency;  /* its song's plan's */
    uint64_t made;    /* frames of records handed over */
    uint64_t seq;     /* records handed over */
    uint64_t ring_w;  /* its song's ring: frames written (with the wraps) */
    uint32_t pending; /* R_* for the next record */
  } a;
  float a_out[DAW_MAX_BLOCK * 2]; /* the ahead plan's master: silence */
  DAW_RING recs;                  /* REC: ahead -> live */
  /* The ahead side's thread (a3; 0 window: none, the ahead side run on
   * the realtime thread when the live side runs out): it makes records
   * up to want (what the live side has replayed and the window), cut on
   * the live side's cycles (quantum), and sleeps on bell when it's
   * there -- rung by the live side each cycle and after a command */
  uint32_t window; /* frames */
  int threaded;
  pthread_t thread;
  _Atomic uint64_t want;
  _Atomic uint64_t made; /* a.made, for the live side and the UI */
  _Atomic uint32_t bell, quantum, quit;

  /* the live side's (engine.c): the records replayed */
  SONG *song;
  /* the pool's count worked out as it plays (CMD_THREADS: the pool
   * with it, the UI side's own pointer being the UI's) */
  struct DAW_POOL *rt_pool;
  DAW_ADAPT adapt;
  int adapting;
  int64_t pos; /* frames: what goes into the plan */
  /* the song's plan's latency (d9b): what's heard is pos - latency, not
   * before heard_from (where the playhead last started or jumped) */
  int64_t latency, heard_from;
  size_t next; /* the score's next event (the live tracks') */
  /* the record being replayed: its flags (the transport as published)
   * and the count-in's beats left; frames of it taken so far */
  uint32_t flags, counting;
  uint32_t rec_off;
  uint64_t taken;       /* frames of records replayed */
  uint32_t ahead_xruns; /* cycles the ahead side was late for */
  /* a track played live while it's ahead (its notes heard a window late
   * meanwhile): what the UI is asked to keep live (0 none) */
  uint32_t wants;
  /* songs forwarded to the ahead side and not yet switched to here:
   * room kept in garbage for the ones they replace */
  uint32_t songs_flying;
  /* the last song forwarded, until it's switched to here: what the
   * commands after it are for, taken once it is (NULL none) */
  SONG *awaited;
  /* the ahead plan's meters of the records replayed this cycle, summed
   * (peaks: the highest) */
  float ahead_meters[DAW_ENGINE_METERS][DAW_METER_VALUES];
  int64_t rec_from; /* where the take's pass began */
  /* recording: the capture written (NULL none), whether it runs (the
   * transport playing past the count-in) and the tail's frames left
   * once it doesn't */
  DAW_CAPTURE *cap;
  enum { CAP_WAIT, CAP_RUN, CAP_TAIL } cap_state;
  uint32_t cap_tail;
  /* the notes recorded and sounding (d4c), their velocities: struck
   * again after a jump; a MIDI lane's each (m3) */
  uint64_t rec_held[DAW_CAPTURE_MIDI][2];
  float rec_vel[DAW_CAPTURE_MIDI][128];
  UDSP_OSC click;
  UDSP_RAMP click_env;
  float load;
  uint32_t xruns;
  float peak[DAW_ENGINE_METERS][2];
  float ms[DAW_ENGINE_METERS][2];
  /* this cycle's inputs (daw_engine_input), and the inputs' peaks */
  const float *in[DAW_ENGINE_INPUTS];
  float in_peak[DAW_ENGINE_METERS - 1][2];
  float click_mono[DAW_MAX_BLOCK];
  float click_buf[DAW_MAX_BLOCK * 2];
  /* the preview playing (the UI's when it's handed back), its voice */
  DAW_PREVIEW *preview;
  UDSP_SAMPLE preview_smp;
  UDSP_SAMPLER_VOICE preview_voice;
  /* live MIDI: this cycle's events (daw_engine_midi), the tracks
   * hearing them (m3; those staged by CMD_MIDI_LISTEN until the last),
   * the notes sounding -- each on its track until its off --, and the
   * sustain pedals down (a port's, a bit a channel) */
  DAW_MIDI_EVENT live[DAW_ENGINE_MIDI];
  uint32_t n_live, next_live;
  DAW_ENGINE_LISTENER listen[DAW_ENGINE_LISTENERS],
      listen_next[DAW_ENGINE_LISTENERS];
  uint32_t n_listen;
  LIVE_NOTE lnote[LIVE_NOTES];
  uint32_t n_lnote;
  uint32_t next_live_id; /* the last one given, DAW_NOTE_ID_LIVE off */
  uint16_t sustain[LIVE_PORTS];
  /* m7 e5a: each port's channel's last bend (-1..1), pressure and CC 74
   * (0..1), by DAW_EXPR_* (an MPE note takes them at its on), and which
   * were sent (bit k dimension k) */
  float mpe_last[LIVE_PORTS][16][DAW_EXPRS];
  uint8_t mpe_has[LIVE_PORTS][16];
  /* each port's channel's RPN / NRPN selected (midi.h's DAW_MIDI_PARAM) */
  DAW_MIDI_PARAM param[LIVE_PORTS][16];
  /* MIDI going out (m4a): the output's clock (frames processed; the
   * last cycle's first frame), the graph's output latency
   * (daw_engine_midi_delay's), the queue by due, what each slot's
   * hardware sounds, what a full queue dropped */
  uint64_t clock, cycle_from;
  _Atomic uint32_t mout_delay;
  MOUT mq[MOUT_QUEUE];
  uint32_t n_mq;
  MOUT_HELD held_out[DAW_ENGINE_MIDI_OUTS][16][128];
  uint32_t mout_dropped;
  /* SysEx going out (m5): the pool, its bytes used and the messages in
   * the queue holding some */
  uint8_t sx_pool[SX_POOL];
  uint32_t sx_used, sx_pending;
  /* by slot, the SysEx in the queue and when the last one ended going
   * out (the output's clock); the librarian's send going (m5b, NULL
   * none); what came in for the UI (its bytes, and a length and port
   * a message: SX_SEEN) */
  uint32_t sx_slot_n[DAW_ENGINE_MIDI_OUTS];
  uint64_t sx_slot_end[DAW_ENGINE_MIDI_OUTS];
  DAW_ENGINE_SYSEX *sx_job;
  DAW_RING sx_seen, sx_seen_len;
  /* the clock (m4b): the slots it goes to (daw_engine_midi_clock's),
   * those started (a start or continue sent, a stop owed), the next
   * clock (24 a quarter note from the song's start), and whether it's
   * placed (0 after a stop or a jump: found again from the playhead, its
   * song position sent) */
  _Atomic uint32_t clk_slots;
  uint32_t clk_on;
  int64_t clk_next;
  int clk_placed;
};

/* engine_midiout.c's, the live side's: what `plan`'s last process sent,
 * from the output's frame `at` (its first), held back by its latency and
 * the graph's; and a song switched to `plan` -- the notes a MIDI Out no
 * longer in it (or sending elsewhere) holds, ended now */
void daw_engine_mout_take(DAW_ENGINE *engine, const DAW_PLAN *plan,
                          uint64_t at);
void daw_engine_mout_switch(DAW_ENGINE *engine, const DAW_PLAN *plan);
/* and the clock over the plan's frames [pos, pos + frames) of the song
 * whose tempo is `tempo_map`, from the output's frame `at`, before what the
 * plan sent there: started where it rolls, stopped where it doesn't
 * (rolling 0), and its song position sent again where it moved
 * (engine->clk_placed 0: a jump's) -- held back as the notes are */
void daw_engine_mout_clock(DAW_ENGINE *engine, const DAW_PLAN *plan,
                           const DAW_TEMPO_MAP *tempo_map, int rolling,
                           int64_t pos, uint32_t frames, uint64_t at);

/* engine.c's, the two sides': track id's index in `song` (1, or 0 none);
 * whether two tempo maps are the same; a command for a plan (a
 * parameter, a fader, a send, mute / solo, a rack chain's) */
int daw_engine_track_index(const SONG *song, uint32_t id, size_t *tick);
int daw_engine_same_tempo(const DAW_TEMPO_MAP *a, const DAW_TEMPO_MAP *b);
void daw_engine_to_plan(DAW_PLAN *plan, const CMD *cmd);
/* engine_ahead.c's: records made up to `until` frames of them (fewer
 * when the rings are full; none past a new song's, the live side's
 * commands after it coming next), its commands taken first */
void daw_engine_ahead_run(DAW_ENGINE *engine, uint64_t until);

#endif
