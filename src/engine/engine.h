#ifndef DAW_ENGINE_H
#define DAW_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#include "capture.h"
#include "device.h"
#include "midi.h"
#include "model.h"

/* The realtime engine: a project playing live. Two sides, two threads:
 *
 * - the UI side (one thread) builds a song from the project -- its plan
 *   (from the song before it, so device instances carry on: plan.h) and
 *   its score -- and hands it over, sends the transport's commands, and
 *   reads the state back;
 * - the realtime side is daw_engine_process(), called by a driver
 *   (src/io/driver.h) for every cycle: it takes the commands, switches
 *   songs at the cycle's start, plays the score's notes on their frames
 *   (a block cut at every note, the loop's end and the metronome's
 *   clicks, as the offline render cuts them: the same bits), and
 *   publishes the state.
 *
 * Between them: a command ring UI -> realtime, a ring of finished songs
 * realtime -> UI (freed by daw_engine_collect: the realtime side never
 * frees), the state in a seqlock and the meters in relaxed atomics. The
 * realtime side never allocates, locks, or waits (tests/engine_test.c
 * checks it with malloc and the mutexes wrapped). */

typedef struct DAW_ENGINE DAW_ENGINE;

/* live MIDI events a cycle takes (daw_engine_midi); more are dropped */
#define DAW_ENGINE_MIDI 256

/* the meters published: the master and 256 tracks (and the tracks'
 * inputs) */
#define DAW_ENGINE_METERS 257
/* the audio inputs a cycle carries (plan.h's DAW_PLAN_INPUTS) */
#define DAW_ENGINE_INPUTS 16

typedef struct {
  int64_t frame;       /* the playhead: rolling, the frame heard */
  int64_t latency;     /* the song's (plan.h's daw_plan_latency, d9b) */
  int64_t song_end;    /* frames; 0 without a song */
  uint32_t generation; /* the song playing: daw_engine_install's count */
  uint32_t playing, looping, metronome;
  /* a capture running (d4b); the count-in's beats left (0: none), and
   * where the take's pass began on the timeline (frames) */
  uint32_t recording, counting;
  int64_t rec_from;
  uint32_t xruns;   /* the driver's count */
  float load;       /* the last cycle's processing time over its length */
  uint32_t threads; /* the songs' ops run on (the pool's in use; p3) */
  /* playing ahead (daw_engine_set_ahead): how far (frames; 0 on the
   * realtime thread or off), and the cycles its thread was late for */
  uint32_t ahead, ahead_late;
  /* a track played on the MIDI keyboard while it's ahead (its notes a
   * window late): daw_engine_keep_live it and install the song again
   * to have it live (a4); 0 none */
  uint32_t ahead_wants;
} DAW_ENGINE_STATE;

typedef struct {
  float peak[2]; /* left, right: linear, falling 20 dB in 1.5 s */
  float rms[2];  /* over ~300 ms */
} DAW_METER;

/* the UI side --------------------------------------------------------- */

DAW_ENGINE *daw_engine_new(uint32_t rate);
uint32_t daw_engine_rate(const DAW_ENGINE *engine);
/* after the driver stopped calling daw_engine_process */
void daw_engine_free(DAW_ENGINE *engine);

/* the host's services the next songs' instances get (stream.h's
 * DAW_HOST: the streaming slots), before the first install; NULL none.
 * It outlives the engine. */
struct DAW_HOST;
void daw_engine_set_host(DAW_ENGINE *engine, const struct DAW_HOST *host);
/* the threads the next songs' ops run on (pool.h: a live pool, its
 * workers realtime as the driver's thread -- notes/daw-threads.md
 * p3), before their install; NULL the realtime
 * thread alone. It outlives the engine. */
struct DAW_POOL;
void daw_engine_set_pool(DAW_ENGINE *engine, struct DAW_POOL *pool);
/* the pool's threads in use from the next cycle (1 .. its count: a
 * project's last, its hint), and whether the realtime side works the
 * count out as it plays from there (adapt.h: one until a cycle's one-
 * thread estimate gets near the deadline); after daw_engine_set_pool.
 * 0 when the command ring is full. */
int daw_engine_threads(DAW_ENGINE *engine, unsigned threads, int adapt);
/* playing ahead (notes/daw-threads.md "a") for the next songs
 * installed: the tracks that can (plan.h's daw_plan_ahead_tracks, the
 * MIDI keyboard's kept live) in a plan of their own, the rest around
 * it; off, one plan as before (also for profiling). ms: how far ahead
 * (DAW_ENGINE_AHEAD_MS by default, at most 200), on a thread of its own
 * -- the transport's changes heard that much late, the ahead tracks'
 * knobs too; 0: on the realtime thread, the cycle's frames at a time
 * (the suites: the same bits as off). Before the driver starts, as
 * daw_engine_set_pool; 0 if the thread wouldn't start. */
#define DAW_ENGINE_AHEAD_MS 50
int daw_engine_set_ahead(DAW_ENGINE *engine, int on, uint32_t ms);
/* what its thread runs first, as the driver's (denormals flushed: the
 * engine knows no CPU); before daw_engine_set_ahead */
void daw_engine_set_thread_start(DAW_ENGINE *engine, void (*start)(void));
/* the ahead side's thread caught up: what the live side wants made
 * (the window past what it's replayed) is (the suites: before a cycle,
 * so it finds every frame there) */
int daw_engine_ahead_ready(DAW_ENGINE *engine);
/* how far ahead it plays (frames; 0 on the realtime thread) */
uint32_t daw_engine_window(const DAW_ENGINE *engine);
/* the track (its id) the next songs keep live -- one played on the
 * keyboard (DAW_ENGINE_STATE.ahead_wants) -- and those live in the song
 * before stay so (0: none more) */
void daw_engine_keep_live(DAW_ENGINE *engine, uint32_t track_id);
/* the plan of the last song installed (the UI side's: its instances'
 * states, daw_plan_state; its shadow values), NULL before the first */
struct DAW_PLAN *daw_engine_plan(DAW_ENGINE *engine);

/* daw_engine_install's err when the ring is full: the realtime side
 * hasn't taken the commands sent */
#define DAW_ENGINE_BUSY "the engine is busy"

/* the project as the song to play next; 0 with the reason in err (a
 * rate other than the engine's, out of memory, the ring full:
 * DAW_ENGINE_BUSY) */
int daw_engine_install(DAW_ENGINE *engine, const DAW_PROJECT *project,
                       char *err, size_t errlen);
/* frees the songs the realtime side is done with */
void daw_engine_collect(DAW_ENGINE *engine);
/* the last song installed's generation (0 none), and the newest freed:
 * no song at or before it is read any more (what a clip's render waits
 * for, tonal.h) */
uint32_t daw_engine_generation(const DAW_ENGINE *engine);
uint32_t daw_engine_retired(const DAW_ENGINE *engine);

/* the transport; 0 when the command ring is full */
int daw_engine_play(DAW_ENGINE *engine);
/* the same after a count-in, stopped: bars of the metronome's clicks at
 * the playhead's tempo (heard whether it's on or not), then on from
 * there (0: none, daw_engine_play's) */
int daw_engine_play_count(DAW_ENGINE *engine, uint32_t bars);
int daw_engine_stop(DAW_ENGINE *engine); /* every held note off */
int daw_engine_locate(DAW_ENGINE *engine, int64_t tick);
/* a loop over [start, end) ticks; on = 0 plays straight through */
int daw_engine_loop(DAW_ENGINE *engine, int on, int64_t start, int64_t end);
int daw_engine_metronome(DAW_ENGINE *engine, int on);
/* a device's parameter (its id; the index into its type's params) set
 * while it plays, without a new song: at the next cycle's start, the
 * device gliding there itself; a rack's macro moving what it's mapped
 * to there. Set the model's value too (the next song is built from it:
 * control.h's daw_control_move, the mappings' targets with it). */
int daw_engine_param(DAW_ENGINE *engine, uint32_t device_id, uint32_t index,
                     float value);
/* a track's fader and pan (its id; 0 the master's) moved while it
 * plays (d5a), gliding there from the next cycle without a new song.
 * Set the model's too (the next song is built from it). */
int daw_engine_mixer(DAW_ENGINE *engine, uint32_t track_id, float volume,
                     float pan);
/* a track's send to return `idx` (d5b; a linear gain) moved while it plays,
 * gliding there, from off too (d9a). Set the model's too. */
int daw_engine_send(DAW_ENGINE *engine, uint32_t track_id, uint32_t idx,
                    float gain);
/* a track's mute and solo (its id) while it plays (d9a): what's heard
 * worked out again, gliding there, no new song. Set the model's too. */
int daw_engine_track(DAW_ENGINE *engine, uint32_t track_id, int mute, int solo);
/* a rack chain's mixer (the rack's id, daw_rack_inner's index): its
 * volume, pan, mute and solo, live (d9a); its send to the rack's return
 * k. Set the model's too. */
int daw_engine_chain(DAW_ENGINE *engine, uint32_t rack_id, uint32_t index,
                     const DAW_MIXER *mixer);
int daw_engine_chain_send(DAW_ENGINE *engine, uint32_t rack_id, uint32_t index,
                          uint32_t idx, float gain);
/* recording (d4b; capture.h): `capture`'s lanes written from their input slots
 * while the transport plays, from the next cycle -- or once it plays,
 * past its count-in -- until it stops or the next call (NULL: no new
 * one), then its tail, then capture->done set: the UI's again (stopped before
 * it ran: done then, empty). A capture
 * already there is done at once when another replaces it (its tail
 * cut). */
int daw_engine_record(DAW_ENGINE *engine, DAW_CAPTURE *capture);

/* a sound played beside the song, the browser's preview: frames
 * (malloc'd, interleaved, 1 or 2 channels) at rate, played once at its
 * own pitch. The engine's from the call (the struct too, malloc'd) until
 * it hands it back -- replaced, stopped or done -- and
 * daw_engine_collect frees it. NULL stops the one playing. 0 when the
 * command ring is full (p freed then). */
typedef struct {
  float *frames;
  uint32_t frame_count, rate, channels;
} DAW_PREVIEW;
int daw_engine_preview(DAW_ENGINE *engine, DAW_PREVIEW *preview);

/* a note played live on a track (its id), at the next cycle's start */
int daw_engine_note(DAW_ENGINE *engine, uint32_t track_id,
                    DAW_NOTE_EVENT event);

/* the tracks hearing the MIDI in (m3): each a track (its id), the port
 * it takes (an input slot, midi.h's; DAW_MIDI_PORT_ANY every port,
 * DAW_MIDI_PORT_NONE none: the computer keyboard's alone, a port not
 * there), the channel (0 every one, else 1-16), and whether it plays
 * what it hears (0: recorded only, its monitoring off). From the next
 * cycle; a note sounding keeps its tracks until its note off. A note
 * from a port and channel two tracks take plays on both, each its own
 * id. At most DAW_ENGINE_LISTENERS (the rest left out); 0 if the
 * commands are full. */
#define DAW_MIDI_PORT_ANY 0xff
#define DAW_MIDI_PORT_NONE 0xfe
#define DAW_ENGINE_LISTENERS 32
typedef struct {
  uint32_t track_id;
  uint8_t port, channel, play;
  /* m7 e5a: an MPE zone (model.h's DAW_MPE_*; the channel then not looked
   * at): a note on a member channel gets that channel's bend (times
   * `bend` semitones, 0 DAW_MPE_BEND), pressure (channel or poly) and CC
   * 74 as its own expressions (DAW_EV_EXPR, recorded into its curves),
   * those sent before its on with it; the master channel's go to the
   * track as ever */
  uint8_t mpe, bend;
} DAW_ENGINE_LISTENER;
int daw_engine_midi_listen(DAW_ENGINE *engine,
                           const DAW_ENGINE_LISTENER *listener, size_t count);
/* one track (0 none) playing every port's every channel */
int daw_engine_midi_track(DAW_ENGINE *engine, uint32_t track_id);
/* the MIDI events the realtime side played since the last call, oldest
 * first (at most max; a slow reader misses some, 512 at most wait):
 * the screen's notes held, a controller to learn */
size_t daw_engine_midi_seen(DAW_ENGINE *engine, DAW_MIDI_EVENT *out,
                            size_t max);

/* 0 until the realtime side ran once */
int daw_engine_state(DAW_ENGINE *engine, DAW_ENGINE_STATE *state);
/* 0 the master, 1 + i the song's track i */
DAW_METER daw_engine_meter(DAW_ENGINE *engine, size_t i);
/* track i's input: its peaks (no RMS) while it's in the song with an
 * input, whether heard or not -- what an armed track's meter shows */
DAW_METER daw_engine_input_meter(DAW_ENGINE *engine, size_t track);

/* MIDI out (m4a): the driver's output slots (io/driver.h's
 * DAW_DRIVER_MIDI_OUTS), and what's held back for the graph's output
 * latency (frames: the driver's info's out_latency) on top of the
 * song's own -- so the hardware sounds with what's heard. Set any time. */
#define DAW_ENGINE_MIDI_OUTS 8
void daw_engine_midi_delay(DAW_ENGINE *engine, uint32_t frames);
/* the slots the clock goes to (bit k slot k; m4b): 24 a quarter note
 * from the tempo map while the transport rolls, a start (from the song's
 * start) or a song position and continue where it starts and wherever
 * it jumps, a stop where it stops (and to a slot taken off) -- each
 * held back as the notes are. Set any time. */
void daw_engine_midi_clock(DAW_ENGINE *engine, uint32_t slots);

/* SysEx, the librarian's (m5b) -------------------------------------------
 * A .syx's messages (each F0 .. F7, at most DAW_MIDI_SYSEX_MAX) out on an
 * output slot one at a time: each once the one before has gone whole
 * and `gap` frames after it, straight out (not held back for the song).
 * The UI's to make, and to free once `done` is set -- all of them sent,
 * cancelled (after the one going), another send taking its place, or
 * the engine freed; the bytes aren't read after a message is queued. */
typedef struct {
  const uint8_t *bytes;
  const size_t *at, *len;
  size_t n;
  uint32_t slot, gap;
  _Atomic uint32_t sent; /* the engine's: messages queued so far */
  _Atomic int cancel;    /* the UI's */
  _Atomic int done;      /* the engine's */
} DAW_ENGINE_SYSEX;
/* from the next cycle; 0 if the commands are full */
int daw_engine_sysex_send(DAW_ENGINE *engine, DAW_ENGINE_SYSEX *sysex);
/* the SysEx that came in (from every input slot, heard by a track or
 * not), oldest first: the next one's bytes into buf (at most cap: past
 * it the rest dropped), its input slot in *port (NULL not asked); its
 * length, 0 none. DAW_ENGINE_SYSEX_SEEN bytes wait at most, the next
 * that wouldn't fit dropped. */
#define DAW_ENGINE_SYSEX_SEEN (1u << 20)
size_t daw_engine_sysex_seen(DAW_ENGINE *engine, uint8_t *buf, size_t cap,
                             uint8_t *port);

/* the realtime side ---------------------------------------------------- */

/* this cycle's live MIDI (offsets into its frames: one past the end
 * plays at its last frame), before daw_engine_process: the project's
 * learned controllers first (their parameters moved at their frames,
 * the events theirs alone), then notes and controllers to the tracks
 * hearing them (daw_engine_midi_listen) at their frames, the sustain
 * pedal (CC 64, a port's channel's) holding their offs, CC 120 / 123
 * ending them (the port's channel's). The UI side moves its model from the same
 * events (daw_engine_midi_seen, control.h's daw_learn_apply). */
void daw_engine_midi(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event,
                     uint32_t count);

/* this cycle's audio inputs, before daw_engine_process: `count` mono frame
 * arrays (NULL silent), as many frames as the process gets, the input
 * slots an audio track's input reads (model.h's DAW_TRACK.slot); the
 * engine reads them in this cycle only */
void daw_engine_input(DAW_ENGINE *engine, const float *const *in,
                      uint32_t count);

/* frames (any number) of interleaved stereo into out */
void daw_engine_process(DAW_ENGINE *engine, float *out, uint32_t frames);
/* after it, the MIDI that goes out in that cycle (at most max; the rest
 * waits, a frame late): the MIDI Outs' messages, each at its frame in
 * the cycle (one already late at 0), its output slot, in order of time
 * (one frame's in the order sent) */
typedef struct {
  uint32_t offset;
  uint8_t slot, len, b[3];
  /* a SysEx's piece (m5; len 0): sx_len bytes, F0 first if it begins
   * the message, F7 last if it ends it, its data cut in sixes but for the
   * last piece (UMP's packets: midi.h's daw_midi_sysex_ump) -- valid until
   * the next daw_engine_process. A long one goes DAW_ENGINE_SYSEX_CYCLE
   * bytes a cycle, the slot's other messages after it (real-time ones,
   * the clock's, between its pieces) */
  uint32_t sx_len;
  const uint8_t *sx;
} DAW_ENGINE_MIDI_OUT;
#define DAW_ENGINE_SYSEX_CYCLE DAW_MIDI_SYSEX_PIECE
size_t daw_engine_midi_out(DAW_ENGINE *engine, DAW_ENGINE_MIDI_OUT *midi_out,
                           size_t max);
/* the driver's view of the cycle before: published with the state */
void daw_engine_report(DAW_ENGINE *engine, float load, uint32_t xruns);

#endif
