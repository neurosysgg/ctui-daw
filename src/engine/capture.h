#ifndef DAW_CAPTURE_H
#define DAW_CAPTURE_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* Recording (d4b): the armed tracks' inputs as the realtime side
 * captures them, handed to a writer outside the engine (io/recorder.c:
 * a thread, WAV files). The memory and the protocol only -- no I/O, no
 * locks, as stream.h's slots: each side owns its fields.
 *
 * A capture is the UI side's: made for a take, a lane for each armed
 * track (its input slots, a ring), handed to the engine
 * (daw_engine_record) and freed only once `done` is set and the writer
 * has drained it. The engine writes every lane's frames while the
 * transport plays (the count-in past), and goes on `tail` frames after
 * the transport stops or the capture's taken back -- the round trip's
 * worth, so what was played to the last frames comes in too -- then sets
 * `done` and lets it go. A lane's ring full (the writer behind) drops
 * the frames and counts them in `lost`.
 *
 * The file and the timeline: lane frame j was captured while the engine
 * played timeline frame pos(j); the marks say where -- from mark k's
 * `file` frame on, pos runs on from its `pos` (the start, each loop
 * pass, a locate). What the performer played along to timeline frame q
 * reaches the input `latency` frames after q left the engine (out to the
 * speakers, back through the interface): daw_capture_segments puts lane
 * frame j + latency at pos(j).
 *
 * MIDI (d4c): the notes the engine plays live on each of `midi_track`
 * (m3: every MIDI track recording, a lane each) while the capture runs,
 * as heard -- a note's off when it ended, the sustain
 * pedal's release included -- each at the timeline's tick, in the tempo
 * it played at: where the performer heard the song when they played it
 * (the frame it sounded from less `midi_latency`, not before the pass
 * began). A note held across a loop's end, a locate or a tempo change is
 * ended there and struck again where the playhead went on; one held at
 * the stop ends at the stop. The notes are a list the engine appends to
 * (full: the rest counted in `notes_lost`), the UI's to read once it's
 * done. */

#define DAW_CAPTURE_LANES 16
#define DAW_CAPTURE_MARKS 1024
#define DAW_CAPTURE_RING (1u << 18) /* frames a lane holds: 5.5 s at 48k */

typedef struct {
  uint32_t track_id;
  int slot[2];              /* the input slots (slot[1] -1: mono) */
  uint32_t channels;        /* 1 or 2: the file's */
  int64_t latency;          /* frames: out + in + the manual offset */
  float *ring;              /* DAW_CAPTURE_RING frames, interleaved */
  _Atomic uint64_t written; /* frames: the engine's */
  _Atomic uint64_t read;    /* frames: the writer's */
  _Atomic uint64_t lost;    /* frames dropped, the ring full */
} DAW_CAPTURE_LANE;

typedef struct {
  uint64_t file; /* the lanes' frame */
  int64_t pos;   /* the timeline's frame there */
} DAW_CAPTURE_MARK;

/* the MIDI tracks a take records at most (m3), a MIDI lane each */
#define DAW_CAPTURE_MIDI 16

/* m2: the controllers played on a MIDI lane's track while the capture runs (not
 * the pedal: it's held into the notes), each at its tick as the notes
 * are: a clip lane's kind and number (model.h's DAW_CLIP_CTL) and its
 * value as the lane holds it (0..1: a bend's rest 0.5, a program n / 127).
 * m7 e5a: a note's expression (MPE's) too -- kind DAW_EV_EXPR, number its
 * dimension, value as its curve holds it (a pitch in semitones), and the
 * note's pitch (a recorded note's, sounding at the tick) */
#define DAW_CAPTURE_CTLS 65536
typedef struct {
  int64_t tick;
  uint8_t kind;
  uint16_t number;
  uint16_t pass;
  float value;
  uint8_t lane;  /* the MIDI lane's (midi_track's index) */
  uint8_t pitch; /* an expression's note's */
} DAW_CAPTURE_CTL;

/* m5c: the SysEx played into a MIDI lane's track while the capture runs,
 * at its tick as the notes are, its bytes in the capture's pool (`len` of
 * them from `at`): DAW_CAPTURE_SX messages, DAW_CAPTURE_SX_BYTES bytes */
#define DAW_CAPTURE_SX 4096
#define DAW_CAPTURE_SX_BYTES (1u << 20)
typedef struct {
  int64_t tick;
  uint32_t at, len;
  uint16_t pass;
  uint8_t lane;
} DAW_CAPTURE_SYSEX;

#define DAW_CAPTURE_NOTES 65536 /* note ons and offs a take holds */

typedef struct {
  int64_t tick; /* on the timeline */
  uint8_t on;   /* 1 a note on, 0 its off */
  uint8_t pitch;
  uint16_t pass;  /* the mark it came after (a loop's pass: d4d's lanes) */
  float velocity; /* 0..1 */
  uint8_t lane;   /* the MIDI lane's (midi_track's index) */
} DAW_CAPTURE_NOTE;

typedef struct {
  DAW_CAPTURE_LANE lane[DAW_CAPTURE_LANES];
  uint32_t n_lanes;
  uint32_t tail; /* frames captured after the stop */
  /* the engine's: where the frames sit on the timeline, how many were
   * captured while playing (the tail's come after), and that it's done
   * (release: everything before it written) */
  DAW_CAPTURE_MARK mark[DAW_CAPTURE_MARKS];
  _Atomic uint32_t n_marks;
  _Atomic uint64_t played;
  _Atomic uint32_t done;
  /* MIDI: the tracks recorded (n_midi of them, a lane each) and their
   * latency, the caller's to fill (what the performer heard of a frame q
   * left the engine `midi_latency` frames earlier: the driver's out); the
   * notes the engine's, every lane's in one list */
  uint32_t midi_track[DAW_CAPTURE_MIDI];
  uint32_t n_midi;
  int64_t midi_latency;
  DAW_CAPTURE_NOTE *notes; /* DAW_CAPTURE_NOTES of them; NULL no MIDI */
  _Atomic uint32_t n_notes;
  _Atomic uint32_t notes_lost;
  DAW_CAPTURE_CTL *ctls; /* DAW_CAPTURE_CTLS of them, with the notes */
  _Atomic uint32_t n_ctls;
  _Atomic uint32_t ctls_lost;
  DAW_CAPTURE_SYSEX *sx; /* DAW_CAPTURE_SX of them, with the notes */
  uint8_t *sx_bytes;     /* DAW_CAPTURE_SX_BYTES */
  uint32_t sx_used;      /* the engine's */
  _Atomic uint32_t n_sx;
  _Atomic uint32_t sx_lost;
} DAW_CAPTURE;

/* the UI side's: `count` lanes (<= DAW_CAPTURE_LANES), their rings, and room
 * for the notes if midi; the lanes' track, slots, channels and latency,
 * the MIDI track and latency, and the tail, are the caller's to fill
 * before it's handed over. NULL out of memory. */
DAW_CAPTURE *daw_capture_new(uint32_t count, int midi);
void daw_capture_free(DAW_CAPTURE *capture);

/* realtime: frames of each lane from the input slots in (NULL silent) */
void daw_capture_write(DAW_CAPTURE *capture, const float *const *in,
                       uint32_t frames);

/* the MIDI lane recording track (its id), -1 none */
int daw_capture_midi_lane(const DAW_CAPTURE *capture, uint32_t track);

/* realtime: a note on or off of MIDI lane `lane` at a tick (dropped and
 * counted when the list is full; an off always fits after its on: the
 * list keeps room for 128 of them a lane); 0 dropped */
int daw_capture_note(DAW_CAPTURE *capture, uint32_t lane, int64_t tick, int on,
                     uint8_t pitch, float velocity);

/* realtime: a controller's value on MIDI lane `lane` at a tick (dropped
 * and counted when the list is full); 0 dropped */
int daw_capture_ctl(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                    uint8_t kind, uint16_t number, float value);
/* realtime: the expression dim of MIDI lane `lane`'s note of pitch at a
 * tick (as daw_capture_ctl); 0 dropped */
int daw_capture_expr(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                     uint8_t pitch, uint8_t dim, float value);
/* realtime: a SysEx (len bytes, copied) on MIDI lane `lane` at a tick
 * (dropped and counted when there's no room); 0 dropped */
int daw_capture_sysex(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                      const uint8_t *data, uint32_t len);
/* the writer's: up to max frames of lane `idx` into out (interleaved, the
 * lane's channels), the ring's room given back; how many */
size_t daw_capture_read(DAW_CAPTURE *capture, uint32_t idx, float *out,
                        size_t max);

/* a stretch of the take on the timeline: frames [offset, offset +
 * length) of the lane's file sounding from timeline frame pos */
typedef struct {
  int64_t pos;
  int64_t offset, length;
} DAW_CAPTURE_SEGMENT;

/* lane k's take as segments (at most max), in the order played -- a
 * later one over an earlier where they overlap (a loop's passes) --,
 * `frames` the lane's file holds; after done. How many. */
size_t daw_capture_segments(const DAW_CAPTURE *capture, uint32_t idx,
                            int64_t frames, DAW_CAPTURE_SEGMENT *out,
                            size_t max);

/* the timeline's frames the take played through, in the order played
 * (pos, then length; offset 0): a stretch from each mark, after done.
 * How many. */
size_t daw_capture_spans(const DAW_CAPTURE *capture, DAW_CAPTURE_SEGMENT *out,
                         size_t max);

#endif
