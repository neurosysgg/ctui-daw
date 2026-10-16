#ifndef DAW_DEVICE_H
#define DAW_DEVICE_H

#include <stddef.h>
#include <stdint.h>

/* The device ABI: what an instrument or effect in a chain is to the
 * engine. Shaped after VST3's audio processor (the user's call, session
 * 216: a VST3 bridge later is one more implementation of this, mostly
 * a translation):
 *
 *   VST3                                  here
 *   IAudioProcessor::setupProcessing      DAW_SETUP to size() and init()
 *   IAudioProcessor::process(ProcessData) process(DAW_PROCESS)
 *     inputEvents (IEventList)              notes, each with its offset
 *     inputParameterChanges                 params, each with its offset
 *     processContext                        transport
 *   ParameterInfo (id, title, units,      DAW_PARAM_INFO
 *     stepCount, defaultNormalizedValue)
 *   normalizedParamToPlain / plainParam-  daw_param_to_norm / from_norm,
 *     ToNormalized, getParamStringByValue   daw_param_text / daw_param_parse
 *   getLatencySamples, getTailSamples     latency(), tail()
 *   IPluginBase::terminate                fini()
 *   IHostApplication                      DAW_SETUP.host (stream.h)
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
 * Realtime: process() runs on the realtime thread -- no allocation, no
 * locks, no I/O. set_param() is for the UI side only, while the instance
 * isn't live yet (init, then every parameter): once a plan plays it,
 * every change reaches it through process(). A device smooths its own
 * parameters (c-µdsp's smooth.h), as a VST3 plugin does.
 *
 * Racks are devices too (role DAW_ROLE_RACK) without a vtable: the plan
 * builder (plan.c) turns a rack's chains into buffer copies, the
 * chains' devices and a sum. */

#define DAW_MAX_BLOCK 1024 /* frames per process() call, at most */

typedef enum {
  DAW_ROLE_INSTRUMENT, /* notes in, a block out (overwritten) */
  DAW_ROLE_EFFECT,     /* a block in place */
  DAW_ROLE_RACK,       /* parallel chains: plan.c */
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
} DAW_NOTE_EVENT;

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

/* where the block is (VST3's ProcessContext) */
typedef struct {
  uint32_t rate;
  uint32_t playing;
  int64_t frame; /* the block's first, on the timeline */
  double beat;   /* quarter notes from the start */
  double bpm;    /* the tempo there */
  uint32_t beats_per_bar;
} DAW_TRANSPORT;

typedef struct {
  float *io; /* frames interleaved stereo frames: in place, or written */
  uint32_t frames;
  const DAW_NOTE_AT *notes;
  uint32_t n_notes;
  const DAW_PARAM_AT *params;
  uint32_t n_params;
  const DAW_TRANSPORT *transport;
} DAW_PROCESS;

struct DAW_HOST; /* stream.h: the host's services (streaming) */

typedef struct {
  uint32_t rate;
  uint32_t max_block;          /* frames: process() never gets more */
  const struct DAW_HOST *host; /* NULL: none */
} DAW_SETUP;

typedef struct {
  const char *id;   /* stable, what a project names: "udsp.svf" */
  const char *name; /* shown */
  DAW_ROLE role;
  uint32_t n_params;
  const DAW_PARAM_INFO *params;
  /* bytes of state for an instance */
  size_t (*size)(const DAW_SETUP *s);
  /* st is zeroed; data is what the device was given (a sample) or NULL;
   * every parameter is set with set_param() right after */
  void (*init)(void *st, const DAW_SETUP *s, const void *data);
  /* the UI side's, before the instance plays: a plain value */
  void (*set_param)(void *st, uint32_t index, float value);
  void (*process)(void *st, const DAW_PROCESS *p);
  /* frames of delay it adds, and frames it sounds on after its input
   * stops (DAW_TAIL_FOREVER: a looping sampler); NULL is 0 */
  uint32_t (*latency)(const void *st);
  uint32_t (*tail)(const void *st);
  /* the panel's sections, named, by DAW_PARAM_INFO.group; NULL: one */
  const char *const *groups;
  uint32_t n_groups;
  /* the parameter (an index) a MIDI controller moves -- 0-127 a CC,
   * DAW_CTL_PRESSURE, DAW_CTL_BEND -- or -1; NULL: none. The engine
   * turns live controllers into those parameters' changes, as a VST3
   * host does through IMidiMapping */
  int (*midi_param)(uint32_t controller);
  /* the UI side's, once the realtime side is done with the instance and
   * just before its state is freed: what it holds outside its state let
   * go (a sampler's streaming slots; VST3's terminate). NULL: nothing */
  void (*fini)(void *st);
} DAW_DEVICE_TYPE;

#define DAW_TAIL_FOREVER UINT32_MAX

/* VST3's controller numbers past the CCs: channel pressure (plain 0..1)
 * and pitch bend (-1..1) */
#define DAW_CTL_PRESSURE 128
#define DAW_CTL_BEND 129

/* the built-in devices (devices.c); NULL for an unknown id */
const DAW_DEVICE_TYPE *daw_device_type(const char *id);
const DAW_DEVICE_TYPE *daw_device_type_at(size_t i);

/* the rack kinds' ids. A drum rack is an instrument rack whose chains
 * (pads) each take one note and play it as another (Ableton's receive
 * and play: C3, so a sampler plays its sample as it is), with choke
 * groups among them (model.h's DAW_CHAIN.play_note, choke) */
#define DAW_INSTRUMENT_RACK "daw.instrument_rack"
#define DAW_EFFECT_RACK "daw.effect_rack"
#define DAW_DRUM_RACK "daw.drum_rack"
/* a rack's parameter 0: the chain selector (0..127) its chains' zones
 * answer */
#define DAW_RACK_SELECTOR 0

/* --- parameters (param.c) ---------------------------------------------- */

/* clamped to the range (and whole for INT, TOGGLE, LIST) */
float daw_param_clamp(const DAW_PARAM_INFO *p, float value);
/* plain <-> a knob's travel, 0..1 (VST3's normalized values) */
double daw_param_to_norm(const DAW_PARAM_INFO *p, float value);
float daw_param_from_norm(const DAW_PARAM_INFO *p, double norm);
/* "1.20 kHz", "250 ms", "-6.0 dB", "35 %", a list's label: the text a
 * panel shows; the bytes it wanted (snprintf's) */
int daw_param_text(const DAW_PARAM_INFO *p, float value, char *buf, size_t len);
/* the text back ("1.2k", "1200 Hz", "-6", a label); 0 if it isn't one */
int daw_param_parse(const DAW_PARAM_INFO *p, const char *text, float *value);
/* a type's parameter by name or by id; -1 if it has none */
int daw_param_index(const DAW_DEVICE_TYPE *t, const char *name);
int daw_param_by_id(const DAW_DEVICE_TYPE *t, uint32_t id);

/* --- the block split at its events (param.c) -----------------------------
 * For a device whose parameters and notes act at their frames: param()
 * for each change and note() for each note at its offset (changes
 * before notes at the same offset), render() for the frames between, in
 * order -- the block cut where something happens. A device working per
 * sample anyway can read p->notes and p->params itself. */
typedef struct {
  void (*param)(void *st, uint32_t index, float value);
  void (*note)(void *st, const DAW_NOTE_EVENT *ev);
  void (*render)(void *st, float *io, uint32_t frames);
} DAW_SPLIT;

void daw_process_split(void *st, const DAW_PROCESS *p, const DAW_SPLIT *s);

#endif
