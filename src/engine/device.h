#ifndef DAW_DEVICE_H
#define DAW_DEVICE_H

#include <stddef.h>
#include <stdint.h>

/* The device ABI: what an instrument or effect in a chain is to the
 * engine. Shaped after VST3's audio processor (decided, session
 * 216: a VST3 bridge later is one more implementation of this, mostly
 * a translation):
 *
 *   VST3                                  here
 *   IAudioProcessor::setupProcessing      DAW_SETUP to size() and init()
 *   IAudioProcessor::process(ProcessData) process(DAW_PROCESS)
 *     inputEvents (IEventList)              notes, each with its offset,
 *                                           and controllers (ctls)
 *     inputParameterChanges                 params, each with its offset
 *     processContext                        transport
 *   ParameterInfo (id, title, units,      DAW_PARAM_INFO
 *     stepCount, defaultNormalizedValue)
 *   normalizedParamToPlain / plainParam-  daw_param_to_norm / from_norm,
 *     ToNormalized, getParamStringByValue   daw_param_text / daw_param_parse
 *   getLatencySamples, getTailSamples     latency(), tail()
 *   IPluginBase::terminate                fini()
 *   IHostApplication                      DAW_SETUP.host (stream.h)
 *   IComponent::getBusInfo (kAudio:       the type's inputs / outputs
 *     BusInfo: busType kMain / kAux,        (DAW_BUS_INFO: main / aux,
 *     channelCount, flags kDefaultActive)   channels, DAW_BUS_DEFAULT_ACTIVE)
 *   ProcessData inputs / outputs          DAW_PROCESS.inputs / outputs
 *     (AudioBusBuffers: numChannels,        (DAW_BUS: channels, silence,
 *     silenceFlags, channelBuffers32)       data -- interleaved)
 *   IComponent::activateBus               DAW_BUS.active, every block
 *   UnitInfo (a parameter's unitId)       groups, DAW_PARAM_INFO.group
 *   ParameterInfo::shortTitle             DAW_PARAM_INFO.short_name
 *   IMidiMapping (controllers,            midi_param(): a CC, pressure or
 *     kAfterTouch, kPitchBend -> params)    bend moves a hidden parameter
 *
 * Differences: values inside are plain (Hz, ms), normalized only at the
 * edge (a VST3 bridge, a knob's travel); buffers are interleaved stereo
 * (c-µdsp's kernels), a bridge copies them planar; a device's state is
 * size() bytes the engine allocates and zeroes, never its own heap.
 *
 * Buses: as in VST3, a type declares its audio inputs and outputs, the
 * main ones first, and every process() gets a buffer for each of them
 * whether it's routed or not (an unrouted input reads silence, an
 * unrouted output is written and dropped). An aux input is a sidechain:
 * the plan routes another track's audio into it (model.h's DAW_ROUTE;
 * Ableton's "Sidechain: Audio From") and marks it active. VST3 switches
 * a bus with activateBus() on the UI side, between processing; here the
 * flag rides along with each block, so a route can change while the
 * instance plays (a bridge calls activateBus when it flips). The main
 * input and output are `io`, in place; a device that reads only `io`
 * needs to know nothing about buses (the built-in ones before d2f).
 *
 * Realtime: process() runs on the realtime thread -- no allocation, no
 * locks, no I/O. set_param() is for the UI side only, while the instance
 * isn't live yet (init, then every parameter): once a plan plays it,
 * every change reaches it through process(). A device smooths its own
 * parameters (c-µdsp's smooth.h), as a VST3 plugin does.
 *
 * Racks are devices too (role DAW_ROLE_RACK) without a vtable: the plan
 * builder (plan.c) turns a rack's chains into buffer copies, the
 * chains' devices and a sum.
 *
 * MIDI effects (role DAW_ROLE_MIDI, d11; Ableton's, VST3's event
 * outputs): notes in, notes out, no audio -- io is NULL, no buses. They
 * sit ahead of an instrument in its chain, and the plan runs them first
 * each block, in the chain's order, their notes_out handed on to what's
 * after them (another MIDI effect, the instrument, a rack's zones) at
 * their offsets. */

#define DAW_MAX_BLOCK 1024 /* frames per process() call, at most */

typedef enum {
  DAW_ROLE_INSTRUMENT, /* notes in, a block out (overwritten) */
  DAW_ROLE_EFFECT,     /* a block in place */
  DAW_ROLE_RACK,       /* parallel chains: plan.c */
  DAW_ROLE_MIDI,       /* notes in, notes out (d11) */
} DAW_ROLE;

/* how a parameter's range maps to a knob's travel (0..1) */
typedef enum {
  DAW_SCALE_LINEAR,
  DAW_SCALE_LOG,    /* geometric: min > 0 (Hz, ms) */
  DAW_SCALE_INT,    /* whole numbers min..max */
  DAW_SCALE_TOGGLE, /* 0 or 1 */
  DAW_SCALE_LIST,   /* labels[0 .. max - min] */
} DAW_SCALE;

enum {
  DAW_PARAM_AUTOMATE = 1u << 0, /* automation and macros may move it */
  DAW_PARAM_HIDDEN = 1u << 1,   /* not on the device's panel */
  /* not a knob on the panel -- drawn by an editor of its own (an LFO's
   * points) -- but kept, saved and sent as any other */
  DAW_PARAM_EDITOR = 1u << 2,
  /* what the type's prepare() works from (a convolver's response: its
   * size, start, end): a new value makes a new instance, the song built
   * again (a knob's at the drag's end), never a change through process()
   * -- so never automated either (VST3 has no such thing: a plugin
   * recomputes on its own threads) */
  DAW_PARAM_REBUILD = 1u << 3,
};

typedef struct {
  uint32_t id;      /* stable across versions: what projects store */
  const char *name; /* "cutoff" */
  const char *unit; /* "Hz", "ms", "dB", "%", "" */
  float min, max, def;
  DAW_SCALE scale;
  const char *const *labels; /* DAW_SCALE_LIST */
  uint32_t flags;
  uint32_t group;         /* its section on the panel: the type's groups[] */
  const char *short_name; /* what its knob shows (7 cells); NULL: name */
} DAW_PARAM_INFO;

/* a note event's `on`: DAW_NOTE_CHOKE stops every voice the device has,
 * fast (a drum rack's choke group: an open hat cut by the closed one) */
#define DAW_NOTE_CHOKE 2

typedef struct {
  uint8_t on;     /* 1 note on, 0 note off, DAW_NOTE_CHOKE */
  uint8_t pitch;  /* MIDI note */
  float velocity; /* 0..1 */
  /* the note's (VST3's noteId): its off and its expressions carry its on's;
   * 0 none -- the note is its pitch. A clip's notes are numbered by the
   * score (from 1), live ones by the engine (DAW_NOTE_ID_LIVE set) */
  uint32_t id;
} DAW_NOTE_EVENT;

#define DAW_NOTE_ID_LIVE 0x80000000u

/* events within a block, sorted by offset (frames from its start) */
typedef struct {
  uint32_t offset;
  DAW_NOTE_EVENT ev;
} DAW_NOTE_AT;

typedef struct {
  uint32_t offset;
  uint32_t index; /* into the type's params */
  float value;    /* plain */
} DAW_PARAM_AT;

/* MIDI's other events, beside the notes (the MIDI update's m1): what a
 * clip's controller lanes give and a keyboard sends, for a device to take
 * as they are (MIDI Out, External Instrument) -- or, where its type maps
 * one through midi_param, as that parameter's change at its offset, never
 * both. Values are wide (MIDI 2.0's resolution fits): a 7-bit controller's
 * 0..1 is n / 127, a 14-bit one's n / 16383. */
typedef enum {
  DAW_EV_CC,            /* number 0-127 */
  DAW_EV_CC14,          /* number 0-31, its LSB number + 32 */
  DAW_EV_RPN,           /* number 0-16383, the data entry's value */
  DAW_EV_NRPN,          /* the same */
  DAW_EV_BEND,          /* value -1..1 */
  DAW_EV_PRESSURE,      /* the channel's */
  DAW_EV_POLY_PRESSURE, /* number the pitch, id the note's */
  DAW_EV_PROGRAM,       /* number 0-127, id the bank (MSB << 7 | LSB) or
                         * DAW_EV_NO_BANK */
  DAW_EV_SYSEX,         /* data, len: F0 .. F7, both there */
  DAW_EV_EXPR,          /* a note's expression (m7, MPE; model.h's
                         * DAW_NOTE_EXPR): number its dimension
                         * (DAW_EXPR_*), id the note's, value pitch's
                         * semitones from the note or pressure's, timbre's
                         * 0..1 -- VST3's note expressions */
} DAW_EV_KIND;

#define DAW_EV_NO_BANK UINT32_MAX

/* a note's expressions' dimensions (DAW_EV_EXPR's number; model.h's
 * DAW_NOTE_EXPR): pitch in semitones from the note's, +-DAW_EXPR_PITCH_MAX
 * (MPE's default), pressure and timbre 0..1; all at rest 0 */
enum { DAW_EXPR_PITCH, DAW_EXPR_PRESSURE, DAW_EXPR_TIMBRE, DAW_EXPRS };
#define DAW_EXPR_PITCH_MAX 48.0f

typedef struct {
  uint8_t kind;    /* DAW_EV_KIND */
  uint8_t channel; /* 0-15 */
  uint16_t number;
  uint32_t id;
  float value;
  uint32_t len;
  /* a SysEx's bytes, in a pool its sender owns for the block at least
   * (the score's, the cycle's input): read in process(), never kept */
  const uint8_t *data;
} DAW_CTL_EVENT;

typedef struct {
  uint32_t offset;
  DAW_CTL_EVENT ev;
} DAW_CTL_AT;

/* VST3's controller number (midi_param's) for `event`, its value in *value; -1
 * for an event no IMidiMapping has (RPN, NRPN, poly pressure, a program,
 * SysEx: VST3 sends those as events of their own) */
int daw_ctl_controller(const DAW_CTL_EVENT *event, float *value);

/* where the block is (VST3's ProcessContext) */
typedef struct {
  uint32_t rate;
  uint32_t playing;
  int64_t frame; /* the block's first, on the timeline */
  double beat;   /* quarter notes from the start */
  double bpm;    /* the tempo there */
  uint32_t beats_per_bar;
  /* the loop (VST3's cycle), frames [loop_start, loop_end): playing goes
   * back to its start at its end */
  uint32_t looping;
  int64_t loop_start, loop_end;
  /* recording (VST3's kRecording): an armed track on Auto hears its
   * input while playing */
  uint32_t recording;
  /* the meter's denominator (beats_per_bar / beat_unit) and where the bar
   * the block starts in began, in quarter notes (VST3's barPositionMusic) */
  uint32_t beat_unit;
  double bar_beat;
  /* the tempo map frame and beat come from (tempo.h; NULL: none, a
   * test's) -- what a MIDI effect places its steps on, to the frame a
   * clip's note on the same tick has -- and the song's key (scale.h: its
   * root, its scale, 0 none) */
  const struct DAW_TEMPO_MAP *tempo;
  int key_root, key_scale;
} DAW_TRANSPORT;

/* --- buses ------------------------------------------------------------- */

typedef enum {
  DAW_BUS_MAIN,
  DAW_BUS_AUX, /* a sidechain */
} DAW_BUS_TYPE;

enum {
  DAW_BUS_DEFAULT_ACTIVE = 1u << 0, /* VST3's kDefaultActive */
};

typedef struct {
  const char *name; /* "Sidechain" */
  DAW_BUS_TYPE type;
  uint32_t channels; /* 2: interleaved stereo is all the plan routes yet */
  uint32_t flags;
} DAW_BUS_INFO;

/* the most buses a type may declare each way */
#define DAW_MAX_BUSES 4

/* a bus's buffer for one block (VST3's AudioBusBuffers) */
typedef struct {
  float *data; /* frames interleaved frames of `channels` */
  uint32_t channels;
  uint32_t active;  /* routed: an inactive input reads zeroes */
  uint64_t silence; /* a bit per channel known silent (VST3's flags) */
} DAW_BUS;

/* a MIDI effect's notes out for a block (VST3's outputEvents): at most
 * cap, by offset (daw_notes_put keeps them so) */
typedef struct {
  DAW_NOTE_AT *at;
  uint32_t n, cap;
} DAW_NOTES;

/* `event` at offset into out, after any at the same offset; 0 when it's full
 * (the plan counts it dropped) */
int daw_notes_put(DAW_NOTES *out, uint32_t offset, DAW_NOTE_EVENT event);

/* a MIDI Out's messages for a block (m4): MIDI 1.0's bytes at their
 * offsets, each `late` frames more (its trim: what the host adds to its
 * own delay, never below none), in order; at most cap -- past it dropped
 * (the host counts them) */
typedef struct {
  uint32_t offset;
  int32_t late;
  uint8_t len;
  uint8_t b[3];
  /* a SysEx (m5; len 0): its bytes, F0 .. F7, the block's (the event's) */
  uint32_t sx_len;
  const uint8_t *sx;
} DAW_MIDI_OUT_AT;

typedef struct {
  DAW_MIDI_OUT_AT *at;
  uint32_t n, cap, dropped;
} DAW_MIDI_OUT;

typedef struct {
  float *io; /* frames interleaved stereo frames: in place, or written */
  uint32_t frames;
  const DAW_NOTE_AT *notes;
  uint32_t n_notes;
  const DAW_PARAM_AT *params;
  uint32_t n_params;
  const DAW_TRANSPORT *transport;
  /* every bus the type declares, in its order: the main input's and
   * output's data are io; NULL / 0 when the host (a test) gives none */
  const DAW_BUS *inputs;
  uint32_t n_inputs;
  DAW_BUS *outputs;
  uint32_t n_outputs;
  /* a MIDI effect's notes out (NULL for the rest) */
  DAW_NOTES *notes_out;
  /* the block's other MIDI events, by offset (an instrument's: a MIDI
   * effect's pass by it to what follows) -- those its type doesn't map */
  const DAW_CTL_AT *ctls;
  uint32_t n_ctls;
  /* a type that sends_midi's way out to its port (NULL: nowhere -- an
   * offline render, a test) */
  DAW_MIDI_OUT *midi_out;
} DAW_PROCESS;

/* input bus i if it's there and routed, else NULL: what a device with a
 * sidechain asks each block */
static inline const DAW_BUS *daw_process_input(const DAW_PROCESS *proc,
                                               uint32_t i) {
  return i < proc->n_inputs && proc->inputs[i].active ? &proc->inputs[i] : NULL;
}

struct DAW_HOST; /* stream.h: the host's services (streaming) */

typedef struct {
  uint32_t rate;
  uint32_t max_block;          /* frames: process() never gets more */
  const struct DAW_HOST *host; /* NULL: none */
  /* the type being made (a run-time type's init reads its plugin);
   * NULL from a caller that doesn't say (a test) */
  const struct DAW_DEVICE_TYPE *type;
  /* what init() will be given (a sample): what a size() may depend on
   * (a convolver's response's length) */
  const void *data;
  /* the parameters it's made with (its DAW_PARAM_REBUILD ones fixed for
   * the instance): what else a size() may depend on (a convolver's
   * stretch); NULL from a caller that doesn't say (the largest then) */
  const float *params;
} DAW_SETUP;

/* a device's own modulation matrix (the synth's: Serum's, Phase
 * Plant's): rows of a source, a destination and an amount -- plain
 * parameters, a LIST each for the first two -- in a group of their own
 * the panel draws as a table, not knobs; a destination stands for a knob
 * (dst_param), so a source dropped on a knob makes a row. The sources a
 * group stands for are drawn in it (an LFO's shape from its shape
 * parameter, an envelope's from its four), with the handle a drag
 * starts from. */
typedef struct {
  uint32_t group; /* the rows' */
  uint32_t rows;
  uint32_t (*row)(int row); /* a row's source parameter; dst, amount follow */
  int (*dst_of)(uint32_t param); /* the destination moving a knob, -1 */
  int (*dst_param)(int dst);     /* the knob a destination moves, -1 */
  double (*travel)(int dst);     /* of the knob's travel, at amount 1 */
  int (*bipolar)(int src);       /* it swings -1..1 (else 0..1) */
  struct {
    uint32_t group; /* drawn in it */
    int src;        /* the source's value in the rows' source list */
    int shape;      /* an LFO's shape parameter (-1: an envelope) */
    uint32_t first; /* the envelope's attack (decay, sustain, release
                     * follow), an LFO's shape again */
    /* an LFO drawn by points (-1: none): its shape's value for them, and
     * its points' parameters -- their count, then x (0..1 of a cycle),
     * y (-1..1) and the curve to the next (-1..1) each, by x */
    int custom, points;
  } sources[4];
  uint32_t n_sources;
  uint32_t max_points;
  /* a drawn LFO's value at `phase` (0..1 of its cycle) from the parameters,
   * as the device plays it */
  float (*points_at)(const float *params, uint32_t points, double phase);
} DAW_MOD_MATRIX;

/* a picture one of a type's groups draws on the panel, in its first knob
 * slot's cells as a matrix's source is (none in the same group), opening
 * the type's own view when clicked: what it draws, of what (the screen
 * knows the kinds; daw.fm's, d8d) */
typedef enum {
  DAW_PICTURE_ALGORITHM,  /* which operators modulate which */
  DAW_PICTURE_WAVE,       /* an operator's wave, a cycle */
  DAW_PICTURE_ENVELOPE,   /* an envelope's shape */
  DAW_PICTURE_SAMPLE,     /* its sample's level (a convolver's response) */
  DAW_PICTURE_MONITOR,    /* what a monitor shows (engine/monitors/) */
  DAW_PICTURE_BANDS,      /* a multiband's: the splits, each band's levels */
  DAW_PICTURE_CURVE,      /* an EQ's response, its bands as nodes on it */
  DAW_PICTURE_TRANSFER,   /* a dynamics device's level out against in */
  DAW_PICTURE_BARS,       /* a graphic EQ's bands as bars, drawn */
  DAW_PICTURE_FILTERBANK, /* a vocoder's bands, their envelopes live */
  DAW_PICTURE_SHAPER,     /* a saturator's curve, a sample out against in */
  DAW_PICTURE_LEVELS,     /* a gain tool's levels in and out, its gain */
  DAW_PICTURE_TRANSIENT,  /* a transient shaper's hit shaped, its gain live */
  DAW_PICTURE_TAPS,       /* a delay's repeats in time */
  DAW_PICTURE_DECAY,      /* a reverb's tail falling, by log time */
  DAW_PICTURE_WIDTHS,     /* a stereo imager's bands, each one's width */
  DAW_PICTURE_RESPONSE,   /* a device's frequency response, its handles */
  DAW_PICTURE_STEPS,      /* an arpeggiator's pattern over a chord held */
} DAW_PICTURE_KIND;

typedef struct {
  uint32_t group;
  DAW_PICTURE_KIND kind;
  int target; /* the type's: an operator, an envelope */
  /* > 0: not a knob slot's cells but the whole height of the panel, this
   * many slots across (one more per knob row past the first), ahead of its
   * group's knobs */
  int cols;
  /* the parameters it draws as handles, in the order the keys go through
   * them: not knobs on the panel (still automated, mapped, learned as
   * any); the kind says what each is (src/ui/bands.h's); NULL none */
  const uint32_t *handles;
  uint32_t n_handles;
  /* its bands' groups (a band display's, an EQ's curve's): n_band_groups
   * of them from band_group, the low band's first -- of those only the
   * selected band's (DAW_DEVICE.band) on the panel, after the picture's
   * own group's; 0 none */
  uint32_t band_group, n_band_groups;
} DAW_PICTURE;

typedef struct DAW_DEVICE_TYPE {
  const char *id;   /* stable, what a project names: "udsp.svf" */
  const char *name; /* shown */
  DAW_ROLE role;
  uint32_t n_params;
  const DAW_PARAM_INFO *params;
  /* bytes of state for an instance */
  size_t (*size)(const DAW_SETUP *setup);
  /* `state` is zeroed; data is what the device was given (a sample) or NULL;
   * every parameter is set with set_param() right after */
  void (*init)(void *state, const DAW_SETUP *setup, const void *data);
  /* the UI side's, before the instance plays: a plain value */
  void (*set_param)(void *state, uint32_t index, float value);
  void (*process)(void *state, const DAW_PROCESS *proc);
  /* frames of delay it adds, and frames it sounds on after its input
   * stops (DAW_TAIL_FOREVER: a looping sampler); NULL is 0 */
  uint32_t (*latency)(const void *state);
  uint32_t (*tail)(const void *state);
  /* realtime: frames gone by while it slept (plan.h's daw_plan_sleep),
   * not run -- its clocks moved on as if it had run on silence (an LFO's
   * phase, its control period's place), so it wakes in time with the
   * song; NULL: nothing keeps time */
  void (*idle)(void *state, uint32_t frames);
  /* the panel's sections, named, by DAW_PARAM_INFO.group; NULL: one */
  const char *const *groups;
  uint32_t n_groups;
  /* the parameter (an index) a MIDI controller moves -- 0-127 a CC,
   * DAW_CTL_PRESSURE, DAW_CTL_BEND -- or -1; NULL: none. The engine
   * turns live controllers into those parameters' changes, as a VST3
   * host does through IMidiMapping (`type`: this one -- a plugin's answers
   * from its own table) */
  int (*midi_param)(const struct DAW_DEVICE_TYPE *type, uint32_t controller);
  /* the UI side's, once the realtime side is done with the instance and
   * just before its state is freed: what it holds outside its state let
   * go (a sampler's streaming slots; VST3's terminate). NULL: nothing */
  void (*fini)(void *state);
  /* its audio buses, main ones first (VST3's getBusInfo); NULL: an
   * effect's one main stereo input, an instrument's none, and one main
   * stereo output either way */
  const DAW_BUS_INFO *inputs;
  uint32_t n_inputs;
  const DAW_BUS_INFO *outputs;
  uint32_t n_outputs;
  /* its modulation matrix, NULL none */
  const DAW_MOD_MATRIX *matrix;
  /* a run-time type's own: the plugin it bridges (bridge.h's
   * DAW_BRIDGE_PLUGIN); NULL for the built-ins */
  const void *plugin;
  /* its groups' pictures (above), NULL none */
  const DAW_PICTURE *pictures;
  uint32_t n_pictures;
  /* the groups a new instance starts folded on the panel (a bit each, by
   * group: 1u << g), from its parameters -- what they leave unused (FM's
   * silent operators); NULL none */
  uint32_t (*folded)(const float *params);
  /* the groups its parameters leave without effect, as they are now (a
   * bit each, by group): not on the panel while so (daw.mbdynamics's
   * bands past its count); NULL none */
  uint32_t (*unused)(const float *params);
  /* the UI side's, after init() and every set_param(), before the
   * instance plays: the work its DAW_PARAM_REBUILD parameters shape (a
   * convolver's response transformed); NULL nothing */
  void (*prepare)(void *state);
  /* a device whose work runs elsewhere (a bridged plugin: its helper;
   * notes/daw-threads.md p4), process() in two halves so its
   * thread takes other work meanwhile: start() up to the block handed
   * off -- 1 handed off, 0 done whole as process() would be (nothing to
   * finish) --, ready() whether the answer is there (no waiting), finish()
   * the rest (waiting for it if it isn't, as process() would). The same
   * `proc` to both; realtime, like process(). NULL: process() alone */
  int (*start)(void *state, const DAW_PROCESS *proc);
  int (*ready)(const void *state);
  void (*finish)(void *state, const DAW_PROCESS *proc);
  /* nonzero: it only reads what passes through it (engine/monitors/) and
   * never sleeps -- what it shows follows its input down to silence */
  int monitor;
  /* nonzero: a device sending to hardware (m4's MIDI Out, a MIDI effect;
   * the External Instrument, an instrument): it gets its track's
   * controllers as well as its notes, writes midi_out, sends to the port
   * its device names (model.h's DAW_DEVICE.port) and keeps its track live
   * (never played ahead). An effect's is held back to what's heard; an
   * instrument's goes out at once, what comes back its latency */
  int sends_midi;
  /* nonzero: an instrument playing the hardware's audio (m4c's External
   * Instrument): its io holds its device's audio source (model.h's
   * DAW_DEVICE.audio_in) as it came in, before process -- silence where
   * there's none (an offline render) -- and the plan adds that input's
   * latency (DAW_DEVICE.in_latency) to what latency() says */
  int takes_audio;
} DAW_DEVICE_TYPE;

/* a type's buses, its own or the default ones above */
const DAW_BUS_INFO *daw_device_inputs(const DAW_DEVICE_TYPE *type,
                                      uint32_t *count);
const DAW_BUS_INFO *daw_device_outputs(const DAW_DEVICE_TYPE *type,
                                       uint32_t *count);

#define DAW_TAIL_FOREVER UINT32_MAX

/* VST3's controller numbers past the CCs: channel pressure (plain 0..1)
 * and pitch bend (-1..1) */
#define DAW_CTL_PRESSURE 128
#define DAW_CTL_BEND 129

/* the devices by id (devices.c): the built-ins, then the run-time
 * types added; NULL for an unknown id */
const DAW_DEVICE_TYPE *daw_device_type(const char *id);
/* the built-ins only, in order (what the panel's lists offer) */
const DAW_DEVICE_TYPE *daw_device_type_at(size_t i);
/* run-time types (a plugin's, src/io/plugins/vst3dev.c), the UI side's: found
 * by id beside the built-ins until removed. 0 out of memory, or the id taken */
int daw_device_type_add(const DAW_DEVICE_TYPE *type);
void daw_device_type_remove(const DAW_DEVICE_TYPE *type);
const DAW_DEVICE_TYPE *daw_device_runtime_at(size_t i);

/* the rack kinds' ids. A drum rack is an instrument rack whose chains
 * (pads) each take one note and play it as another (Ableton's receive
 * and play: C3, so a sampler plays its sample as it is), with choke
 * groups among them (model.h's DAW_CHAIN.play_note, choke) */
#define DAW_INSTRUMENT_RACK "daw.instrument_rack"
#define DAW_EFFECT_RACK "daw.effect_rack"
#define DAW_DRUM_RACK "daw.drum_rack"
/* a MIDI Effect Rack (d11b): its chains' MIDI effects in parallel, what
 * each gives merged into what follows it (an empty chain passes what it
 * takes) */
#define DAW_MIDI_RACK "daw.midi_rack"
/* whether `type` goes ahead of an instrument: a MIDI effect, a MIDI Effect
 * Rack (devices.c) */
int daw_type_midi(const DAW_DEVICE_TYPE *type);
/* whether t's data is one sample read whole, every channel: a
 * convolver's response, a granular's source (devices.c) */
int daw_type_takes_sample(const DAW_DEVICE_TYPE *type);
/* a rack's parameter 0: the chain selector (0..127) its chains' zones
 * answer */
#define DAW_RACK_SELECTOR 0

/* --- parameters (param.c) ---------------------------------------------- */

/* clamped to the range (and whole for INT, TOGGLE, LIST) */
float daw_param_clamp(const DAW_PARAM_INFO *info, float value);
/* plain <-> a knob's travel, 0..1 (VST3's normalized values) */
double daw_param_to_norm(const DAW_PARAM_INFO *info, float value);
float daw_param_from_norm(const DAW_PARAM_INFO *info, double norm);
/* "1.20 kHz", "250 ms", "-6.0 dB", "35 %", a list's label: the text a
 * panel shows; the bytes it wanted (snprintf's) */
int daw_param_text(const DAW_PARAM_INFO *info, float value, char *buf,
                   size_t len);
/* the text back ("1.2k", "1200 Hz", "-6", a label); 0 if it isn't one */
int daw_param_parse(const DAW_PARAM_INFO *info, const char *text, float *value);
/* a type's parameter by name or by id; -1 if it has none */
int daw_param_index(const DAW_DEVICE_TYPE *type, const char *name);
int daw_param_by_id(const DAW_DEVICE_TYPE *type, uint32_t id);

/* --- the block split at its events (param.c) -----------------------------
 * For a device whose parameters and notes act at their frames: param()
 * for each change, note() for each note and ctl() for each of its other
 * events (p->ctls: a note's expressions, m7) at its offset -- changes,
 * then notes, then the rest at the same offset --, render() for the
 * frames between, in order -- the block cut where something happens. A
 * device working per sample anyway can read p->notes and p->params
 * itself. */
typedef struct {
  void (*param)(void *state, uint32_t index, float value);
  void (*note)(void *state, const DAW_NOTE_EVENT *event);
  void (*render)(void *state, float *io, uint32_t frames);
  void (*ctl)(void *state, const DAW_CTL_EVENT *event); /* NULL: none taken */
} DAW_SPLIT;

void daw_process_split(void *state, const DAW_PROCESS *proc,
                       const DAW_SPLIT *split);

#endif
