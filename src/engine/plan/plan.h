#ifndef DAW_PLAN_H
#define DAW_PLAN_H

#include <stddef.h>
#include <stdint.h>

#include "engine/device.h"
#include "engine/midi.h"
#include "engine/model.h"
#include "engine/profile.h"

/* A project compiled for rendering: the tree of groups, tracks, chains
 * and racks flattened into a list of buffer operations (clear, copy, a
 * device's process, a mixer's scaled sum) over buffers allocated once,
 * plus each track's note routing -- which instruments a note reaches,
 * through which racks' key and velocity zones.
 *
 * Built on the UI side (it allocates: every device instance, every
 * buffer); rendering it (daw_plan_note, daw_plan_process) allocates
 * nothing, locks nothing, recurses nowhere -- the realtime thread's.
 *
 * A plan built from the one before it (`prev`, still playing on the
 * realtime thread) keeps prev's instance of every device that's still
 * in the project (the same id, type and data): the new plan takes it
 * over without touching it -- the realtime thread may be in its
 * process() -- and the parameters that changed since are queued:
 * daw_plan_start(), on the realtime thread when it switches plans, hands
 * them to the instances' first process() (offset 0). So
 * a delay's tail and a sounding voice survive an edit. prev frees only
 * what no later plan took. Mute and solo (Ableton's: a soloed track's groups
 * and its own children play; a chain's solo among its rack's chains) and the
 * rack selector are gains (d9a): what isn't heard is still in the plan,
 * still processed, at gain 0 -- so they change while it plays, gliding,
 * its tails ringing on. The plan doesn't keep the project. */

typedef struct DAW_PLAN DAW_PLAN;

/* NULL on failure, with the reason in err (prev then keeps everything);
 * prev may be NULL */
DAW_PLAN *daw_plan_build(const DAW_PROJECT *project, DAW_PLAN *prev, char *err,
                         size_t errlen);
/* the same with the host's services for the instances (stream.h's
 * DAW_HOST: streaming), NULL none */
struct DAW_HOST;
DAW_PLAN *daw_plan_build_host(const DAW_PROJECT *project, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen);
/* the same as the engine plays it: the project's Reduced Latency When
 * Monitoring applies (d9c; an offline render's plan aligns every track) */
DAW_PLAN *daw_plan_build_live(const DAW_PROJECT *project, DAW_PLAN *prev,
                              const struct DAW_HOST *host, char *err,
                              size_t errlen);
void daw_plan_free(DAW_PLAN *plan);
/* a built plan that won't be played: what it kept of prev and other goes back
 * to them, still theirs and still playing, so its free touches only what it
 * made itself. NULL `plan`: nothing */
void daw_plan_hand_back(DAW_PLAN *plan, DAW_PLAN *prev, DAW_PLAN *other);

/* Playing ahead (notes/daw-threads.md "a"; plan_ahead.c): the
 * project in two plans, the tracks that can be rendered ahead of time in
 * one, everything else in the other. Which can: ahead[i] 1 (project->n_tracks
 * of them) for a track with no input (not armed, no audio input routed),
 * not keep (a track's id: the MIDI keyboard's, 0 none), not a return,
 * no MIDI Out in it (what it sends goes out as it plays),
 * keying no device outside it and keyed by none, no device of it moved
 * by a learned controller, and a group only with every track inside it
 * so. */
void daw_plan_ahead_tracks(const DAW_PROJECT *project, uint32_t keep,
                           uint8_t *ahead);
/* ahead[] made consistent after tracks were taken out of it: a group
 * with a live track inside is live */
void daw_plan_ahead_settle(const DAW_PROJECT *project, uint8_t *ahead);
/* an ahead plan plays the track (its id) ahead (NULL: none) */
int daw_plan_ahead_has(const DAW_PLAN *plan, uint32_t track_id);
/* the ahead plan: those tracks (its top ones, whose parent isn't ahead,
 * and theirs inside), each one's chain output (before its fader) in a
 * slot; no sends, no master (what it gives out is silence). live: as
 * daw_plan_build_live's. NULL on failure, the reason in err */
DAW_PLAN *daw_plan_build_ahead(const DAW_PROJECT *project, DAW_PLAN *prev,
                               DAW_PLAN *other, const struct DAW_HOST *host,
                               int live, const uint8_t *ahead, char *err,
                               size_t errlen);
/* the live plan around ahead: everything else, each ahead track's output
 * taken from its slot where its chain was (its sends, meter, fader here;
 * an ahead group's tracks' sends too, in the whole plan's order: the
 * same bits) */
DAW_PLAN *daw_plan_build_around(const DAW_PROJECT *project, DAW_PLAN *prev,
                                DAW_PLAN *other, const struct DAW_HOST *host,
                                int live, const DAW_PLAN *ahead, char *err,
                                size_t errlen);
/* daw_plan_build_live with the previous song's other plan (other: its
 * ahead one, a song played split before) to keep from too -- prev's
 * first; and for the two above: a track moving between the plans keeps
 * its instances, players, delays and racks' modulators */
DAW_PLAN *daw_plan_build_live_from(const DAW_PROJECT *project, DAW_PLAN *prev,
                                   DAW_PLAN *other, const struct DAW_HOST *host,
                                   char *err, size_t errlen);
/* a live plan's ahead plan (built around it), NULL none */
const DAW_PLAN *daw_plan_with(const DAW_PLAN *plan);
/* an ahead plan's slots, and slot k's frames after its last process */
size_t daw_plan_slots(const DAW_PLAN *plan);
const float *daw_plan_slot(const DAW_PLAN *plan, size_t idx);
/* realtime: a live plan around one, the frames its next process takes
 * for each of that plan's slots (slots[k] for slot k; NULL: silence) */
void daw_plan_takes(DAW_PLAN *plan, const float *const *slots);

/* realtime: the kept instances' changed parameters into their queues,
 * once, before the plan's first process */
void daw_plan_start(DAW_PLAN *plan);

/* realtime: a note for track (the project's index), at the start of the
 * next process */
void daw_plan_note(DAW_PLAN *plan, size_t track, const DAW_NOTE_EVENT *event);
/* the same at offset frames into it (p5: a played part's notes at their
 * frames inside one process, not a process ending at each); in order of
 * offset, after any at the same one. At most DAW_PLAN_NOTES_AT a process
 * (each instance's queue holds a few more: a MIDI effect's) */
#define DAW_PLAN_NOTES_AT 64
void daw_plan_note_at(DAW_PLAN *plan, size_t track, uint32_t offset,
                      const DAW_NOTE_EVENT *event);

/* realtime: a MIDI event other than a note (device.h's DAW_CTL_EVENT)
 * for track's instruments (the project's index), at offset frames into
 * the next process: each instrument once (a poly pressure to the zones
 * its key is in) -- as the parameter change its type maps it to
 * (midi_param), else into its process's ctls. A track's MIDI effects
 * pass it by. In order of offset, after any at the same one */
void daw_plan_ctl_at(DAW_PLAN *plan, size_t track, uint32_t offset,
                     const DAW_CTL_EVENT *event);
void daw_plan_ctl(DAW_PLAN *plan, size_t track, const DAW_CTL_EVENT *event);

/* MIDI going out (m4a): what the MIDI Outs (device.h's sends_midi) sent
 * in the plan's last process, in the order sent -- each message at its
 * offset, its device's (by id) and output slot (0-based) -- and how many
 * a full buffer dropped so far. A node with no slot sends nowhere. The
 * plan's latency is what the engine holds them back by (with `late`) */
#define DAW_PLAN_MIDI_OUT 512
/* An instrument's (m4c: an External Instrument's) are `direct`: out at
 * once, not held back -- what comes back is its latency. */
typedef struct {
  uint32_t slot, device;
  DAW_MIDI_OUT_AT at;
  int direct;
} DAW_PLAN_MIDI;
const DAW_PLAN_MIDI *daw_plan_midi_out(const DAW_PLAN *plan, size_t *count);
/* whether device id (a MIDI Out) is in the plan sending to slot (0-based) */
int daw_plan_sends(const DAW_PLAN *plan, uint32_t device, uint32_t slot);

/* the UI side's, before the plan plays (the engine's plans; a render's
 * stay awake: offline, every bit computed): an effect whose inputs stay
 * under db dBFS for its tail (plus its latency; a second when it says
 * no tail) with its output under it too goes to sleep -- not run,
 * silence out -- until an input reaches db or something is queued for
 * it (a parameter, a note). db >= 0: never. */
#define DAW_PLAN_SLEEP_DB (-90.0f)
void daw_plan_sleep(DAW_PLAN *plan, float db);

/* realtime: a parameter's new plain value (clamped) for a device (its
 * id), at the start of the next process; 0 if it isn't in the plan. A
 * rack's macro moves what it's mapped to (control.h), its selector
 * which chains are heard (d9a: their gains gliding) */
int daw_plan_param(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                   float value);
/* realtime: a track's fader and pan (its id; 0 the master's) moved
 * while it plays (d5a), its gains gliding there from the next process;
 * 0 if it isn't in the plan */
int daw_plan_mixer(DAW_PLAN *plan, uint32_t track_id, float volume, float pan);
/* realtime: a track's send `idx` (d5b; a linear gain) moved while it plays,
 * gliding there, from off too (d9a); 0 if the plan has no such send (a
 * return's into one before it) */
int daw_plan_send(DAW_PLAN *plan, uint32_t track_id, uint32_t idx, float gain);
/* realtime (d9a): a track's mute and solo (its id), what's heard worked
 * out again over the tree, the faders and the sends taken before them
 * gliding to 0 or back; 0 if it isn't in the plan */
int daw_plan_track(DAW_PLAN *plan, uint32_t track_id, int mute, int solo);
/* realtime (d9a): a rack's chain (the rack's id, daw_rack_inner's index:
 * its chains, then a drum rack's returns) -- its fader, pan, mute and
 * solo, its rack's other chains following a solo -- and its send k */
typedef struct {
  float volume, pan;
  int mute, solo;
} DAW_PLAN_CHAIN;
int daw_plan_chain(DAW_PLAN *plan, uint32_t rack_id, uint32_t index,
                   const DAW_PLAN_CHAIN *chain);
int daw_plan_chain_send(DAW_PLAN *plan, uint32_t rack_id, uint32_t index,
                        uint32_t idx, float gain);
/* the stems (d5d): from the next process on, track i's output -- after
 * its fader and pan, as its group or the master gets it, its sends'
 * returns not in it -- added into stems[i] (`count` of them; NULL ones and
 * NULL stems: none); the caller zeroes them and moves them along */
void daw_plan_stems(DAW_PLAN *plan, float *const *stems, size_t count);
/* raw (d9e: a freeze's): a stem is what its track's devices gave --
 * before its fader and pan, heard or not (mute, solo) -- still delayed
 * to the master's latency */
void daw_plan_stems_raw(DAW_PLAN *plan, int raw);
/* realtime: a live MIDI event through the project's learned controllers
 * (control.h), their targets' changes queued -- a rack's macro fanned
 * out to its mappings; 1 if one took it (the track's instruments
 * shouldn't get it) */
int daw_plan_learn(DAW_PLAN *plan, const DAW_MIDI_EVENT *event);
/* the value the realtime side last gave a parameter of a device or a
 * rack (its id), into *out; 0 if it isn't in the plan (the tests) */
int daw_plan_value(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                   float *out);

/* the value the realtime side last gave a parameter with its modulation
 * (d13): 2 when it's modulated (*out its base plus its routes' at the
 * last tick, its base before the first), 1 not (*out daw_plan_value's),
 * 0 not in the plan */
int daw_plan_modulated(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                       float *out);

/* any thread's (the screen's live dot, d13): a modulated parameter's value
 * at the last process (1), 0 when it isn't modulated or in the plan */
int daw_plan_mod_now(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                     float *out);
/* any thread's: rack's modulator k's value (-1..1, unipolar 0..1) and its
 * phase (0..1 of a turn) at the last process; 0 when nothing of the rack
 * ticks (no routes) */
int daw_plan_rack_mod(const DAW_PLAN *plan, uint32_t rack_id, int idx,
                      float *value, float *phase);

/* the UI side's: the value the instance now has, so the next plan built
 * from this one doesn't queue it again */
void daw_plan_shadow(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                     float value);
/* notes and changes refused by a full queue, so far */
uint32_t daw_plan_dropped(const DAW_PLAN *plan);

/* realtime: the audio tracks' streaming slots for a block at transport
 * claimed ahead of its process (the offline render's, before its pump:
 * a block starting past a sample's head then has its frames) */
void daw_plan_cue(DAW_PLAN *plan, const DAW_TRANSPORT *transport);

/* the master's next frames (<= DAW_MAX_BLOCK) into out, interleaved
 * stereo; `given` is what the devices are told of the block */
void daw_plan_process(DAW_PLAN *plan, float *out, uint32_t frames,
                      const DAW_TRANSPORT *given);

/* the transport at frame on a tempo map */
void daw_transport_at(DAW_TRANSPORT *transport, const DAW_TEMPO_MAP *tempo_map,
                      uint32_t rate, int64_t frame, int playing);

/* Meters: 0 the master's, 1 + i track i's (after its fader and pan),
 * each DAW_METER_VALUES floats summed over the processes since the last
 * daw_plan_meters_reset(): the largest |sample| left and right, the sum
 * of squares left and right. A track that isn't heard (muted, not
 * soloed) reads 0: its fader's gain is. */
enum { DAW_METER_PEAK_L, DAW_METER_PEAK_R, DAW_METER_SQ_L, DAW_METER_SQ_R };
#define DAW_METER_VALUES 4
const float *daw_plan_meters(const DAW_PLAN *plan, size_t *count);
void daw_plan_meters_reset(DAW_PLAN *plan);
/* each track's input (an audio track with one, in the plan), the largest
 * |sample| left and right since the reset; `count` the tracks */
const float *daw_plan_input_meters(const DAW_PLAN *plan, size_t *count);

/* Inputs (d4a): the audio inputs' frames, mono each, DAW_PLAN_INPUTS of
 * them (NULL: silent) at the next process's first frame -- what an audio
 * track's input slots (model.h's DAW_TRACK.slot) read. An armed track's
 * input is heard as its monitor says (model.h's DAW_MONITOR: Auto
 * while stopped or the transport's recording), in place of its clips. */
#define DAW_PLAN_INPUTS 16
/* realtime: in NULL, all silent */
void daw_plan_inputs(DAW_PLAN *plan, const float *const *in);

/* Delay compensation (d9b): every path delayed to the longest where
 * they meet, so the master is this many frames late against the
 * timeline (its first frames are what came before it: the render drops
 * them, the engine shows the playhead that far back); stems the same;
 * a device's automation read as late as its input is. 0 without a
 * latent device. */
int64_t daw_plan_latency(const DAW_PLAN *plan);
/* the UI's (d9c): an instance's latency moved while it played (a
 * lookahead switched, a plugin's restart) -- the plan's delays no longer
 * fit: build it again (the next takes the figures as they are now) */
int daw_plan_latency_moved(DAW_PLAN *plan);
/* a device's latency as its instance last said (frames; 0 not in it) */
uint32_t daw_plan_device_latency(DAW_PLAN *plan, uint32_t device_id);
/* a track's latency (frames; the plan's figure): what its own path
 * makes its fader's input late by -- its devices', a group's
 * children's -- before it's aligned to the rest */
int64_t daw_plan_track_latency(const DAW_PLAN *plan, uint32_t track_id);
/* the delays it put in (the tests) */
size_t daw_plan_delays(const DAW_PLAN *plan);

/* for the tests and `ctui-daw tree` */
size_t daw_plan_ops(const DAW_PLAN *plan);
size_t daw_plan_buffers(const DAW_PLAN *plan);
size_t daw_plan_instances(const DAW_PLAN *plan);
/* how many of the instances were kept from prev; and a device's state
 * (its id), NULL if it isn't in the plan */
size_t daw_plan_kept(const DAW_PLAN *plan);
const void *daw_plan_state(const DAW_PLAN *plan, uint32_t device_id);
/* instance i (0 .. daw_plan_instances - 1): its state, and the device's
 * id, type and data it was made for (what a plugin's state is kept in
 * before its instance goes: io/plugins/plugins.h's daw_plugins_keep) */
void *daw_plan_instance(const DAW_PLAN *plan, size_t i, uint32_t *device_id,
                        const DAW_DEVICE_TYPE **type, const void **data);
/* instance i's state's bytes (its type's size()): dawbench's census */
size_t daw_plan_instance_size(const DAW_PLAN *plan, size_t i);

/* -DDAW_PROFILE builds (profile.h): the time the plan's steps and buffer
 * ops took since it was built, into phases (DAW_PROF_PHASES of them), and
 * instance i's (daw_plan_instances(), daw_plan_instance's order); 1, or
 * 0 with zeros in a plain build. Read once the realtime side is done. */
int daw_plan_profile(const DAW_PLAN *plan, DAW_PROF_COUNT *phases);
int daw_plan_profile_inst(const DAW_PLAN *plan, size_t i,
                          DAW_PROF_COUNT *counts);

/* what op i (0 .. daw_plan_ops() - 1) would wait for on other threads:
 * the ops before it writing what it reads, every buffer its own
 * (notes/daw-threads.md p0); *count of them */
const uint32_t *daw_plan_op_deps(const DAW_PLAN *plan, size_t i, size_t *count);
/* the UI side's, before the plan plays: its ops run on pool's threads
 * from now on (notes/daw-threads.md p2; the same bits as on
 * one), NULL back on the caller's alone; a pool used by one plan at a
 * time. 0 out of memory (then on one). A PROFILE=1 build keeps them on
 * one (the clock's counters are one thread's). */
struct DAW_POOL;
int daw_plan_pool(DAW_PLAN *plan, struct DAW_POOL *pool);
/* realtime: its pool's workers woken to spin, ahead of the ops (a
 * cycle's start: pool.h's daw_pool_wake); nothing without one */
void daw_plan_wake(DAW_PLAN *plan);
/* realtime: its ops done for the cycle -- the workers asleep now
 * (daw_pool_rest) */
void daw_plan_rest(DAW_PLAN *plan);
/* realtime: what its processes on the pool took since the last call
 * (ns): their wall time on the caller, and the threads' summed work in
 * them -- the same ops on one thread would take about the work (p3's
 * adaptive count); 0, 0 when none ran there */
void daw_plan_cost(DAW_PLAN *plan, uint64_t *wall, uint64_t *work);
/* the UI side's, before the plan plays (the suites', dawbench's
 * --shuffle): its ops put in another order their dependencies allow,
 * picked by seed -- a render after is the same bits, or a dependency is
 * missing. 0 out of memory. */
int daw_plan_shuffle(DAW_PLAN *plan, uint64_t seed);
/* op i's kind ("device", "mix", ...) and its instance's device id (0
 * none): what a tool shows of it */
const char *daw_plan_op(const DAW_PLAN *plan, size_t i, uint32_t *device_id);
/* -DDAW_PROFILE: hook told at the end of every process, on its thread,
 * each op's time in it (ns, daw_plan_ops() of them) and the steps'
 * before the ops (automation, MIDI, modulators, glides); NULL stops it.
 * 1, or 0 in a plain build (never told). */
typedef void (*DAW_PLAN_PROF_HOOK)(void *user, const uint64_t *op_ns,
                                   uint64_t serial_ns);
int daw_plan_profile_hook(DAW_PLAN *plan, DAW_PLAN_PROF_HOOK hook, void *user);

#endif
