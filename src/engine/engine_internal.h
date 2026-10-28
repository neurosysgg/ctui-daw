#ifndef DAW_ENGINE_INTERNAL_H
#define DAW_ENGINE_INTERNAL_H

/* what engine.c (the realtime side) and engine_ui.c (the UI side: the
 * engine made and freed, its commands sent, its state and meters read)
 * share: the engine itself, the songs and the commands between them */

#include "engine.h"

#include <math.h>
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
  /* playing ahead (ctui-wm's notes/daw-threads.md "a"): the tracks that
   * can, in a plan of their own run before plan each segment, plan
   * taking their outputs from its slots (NULL: plan alone) */
  DAW_PLAN *ahead;
  const float **slots;
  DAW_SCORE *score;
  uint64_t (*held)[2]; /* by track: the notes sounding, a bit a pitch */
  uint32_t generation;
} SONG;

typedef enum {
  CMD_SONG,
  CMD_PLAY,
  CMD_STOP,
  CMD_LOCATE,
  CMD_LOOP,
  CMD_METRONOME,
  CMD_NOTE,
  CMD_PARAM,
  CMD_MIDI_TRACK,
  CMD_PREVIEW,
  CMD_RECORD,
  CMD_MIXER,
  CMD_SEND,
  CMD_TRACK,
  CMD_CHAIN,
  CMD_CHAIN_SEND,
  CMD_THREADS,
} CMD_KIND;

typedef struct {
  CMD_KIND kind;
  int on;
  SONG *song;
  int64_t a, b;      /* CMD_LOCATE's tick, CMD_LOOP's range */
  uint32_t track_id; /* CMD_NOTE's, CMD_MIXER's; CMD_PARAM's device id;
                      * CMD_CHAIN's and CMD_CHAIN_SEND's rack id */
  uint32_t index;    /* CMD_PARAM's; CMD_SEND's return; a chain's */
  uint32_t k;        /* CMD_CHAIN_SEND's return */
  float value;       /* CMD_PARAM's; CMD_MIXER's and CMD_CHAIN's volume */
  float pan;         /* CMD_MIXER's, CMD_CHAIN's */
  int solo;          /* CMD_TRACK's and CMD_CHAIN's (on: mute) */
  DAW_NOTE_EVENT ev;
  DAW_PREVIEW *preview;
  DAW_CAPTURE *capture;
  struct DAW_POOL *pool; /* CMD_THREADS' */
} CMD;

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
  int ahead_on;           /* daw_engine_set_ahead's: songs split */
  uint32_t ui_midi_track; /* the last daw_engine_midi_track: kept live */

  /* the realtime side's */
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
  size_t next; /* the score's next event */
  int playing, looping, metronome;
  int64_t loop_tick[2], loop_frame[2];
  int64_t next_click;
  int64_t rec_from; /* where the take's pass began */
  /* the count-in: frames into it and its length (0: none going), a
   * beat's frames */
  int64_t count_at, count_len, count_beat;
  uint32_t count_bar; /* beats a bar */
  /* recording: the capture written (NULL none), whether it runs (the
   * transport playing past the count-in) and the tail's frames left
   * once it doesn't */
  DAW_CAPTURE *cap;
  enum { CAP_WAIT, CAP_RUN, CAP_TAIL } cap_state;
  uint32_t cap_tail;
  /* the notes recorded and sounding (d4c), their velocities: struck
   * again after a jump */
  uint64_t rec_held[2];
  float rec_vel[128];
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
  /* live MIDI: this cycle's events (daw_engine_midi), the track they
   * play (an id), and by pitch the track each sounding note went to, so
   * its note off follows it there; the sustain pedal's held offs */
  DAW_MIDI_EVENT live[DAW_ENGINE_MIDI];
  uint32_t n_live, next_live;
  uint32_t midi_track;
  uint32_t live_track[128];
  uint64_t live_on[2], sustained[2];
  int sustain;
};

#endif
