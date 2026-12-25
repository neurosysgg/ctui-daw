#ifndef DAW_MIDIFX_H
#define DAW_MIDIFX_H

#include <stdint.h>

#include "engine/device.h"

/* The MIDI effects (d11, Ableton's seven; device.h's DAW_ROLE_MIDI):
 * notes in, notes out, each with its offset in the block.
 *
 * - daw.arpeggiator (arp.c): the keys held played one at a time in a
 *   style, at a rate synced to the beat (placed on the tempo map, so a
 *   step falls on the frame a clip's note on the same tick does) or
 *   free; gate, hold, offset, repeats, retrigger, transposed steps (in
 *   semitones or the song's scale), a velocity decay.
 * - daw.chord: up to six shifts played with each note, their
 *   velocities, strummed (with tension, crescendo).
 * - daw.note_length: each note as long as a time or a division, from
 *   its note on or its note off.
 * - daw.pitch: a transpose (in the song's scale too), a range kept by
 *   blocking, folding or limiting.
 * - daw.random: a chance of a note moving by a random choice of steps.
 * - daw.scale: notes into a scale (the song's or one picked).
 * - daw.velocity: velocities through a curve (drive, compand), a range
 *   in and out, randomness; clipped, gated or fixed.
 *
 * A note's off goes where its on went whatever moved in between (the
 * pitch it was turned into is kept), and an output pitch two inputs
 * reach sounds until the last of them lets go. A note made from a note
 * carries its id (m7: its expressions with it -- a chord's copies, an
 * arpeggio's steps of a key, a moved or lengthened note); an off for a note it
 * never saw (held from before it was put in) goes on as it is. No allocation:
 * the state is fixed-size. */

extern const DAW_DEVICE_TYPE daw_arp_type;

/* the Arpeggiator's pattern (its panel's picture): a Cmaj7 (C4 E4 G4 B4)
 * held from the start through it as set, the song playing at 120 BPM for
 * `beats` quarter notes; its notes, in order: each one's pitch, velocity
 * (0..1), start and length (quarter notes; one still on at the end ends
 * there) -- at most cap of them, how many */
typedef struct {
  uint8_t pitch;
  float velocity;
  double beat, length;
} DAW_ARP_STEP;
size_t daw_arp_pattern(const float *params, uint32_t rate, double beats,
                       DAW_ARP_STEP *out, size_t cap);
extern const DAW_DEVICE_TYPE daw_chord_type;
extern const DAW_DEVICE_TYPE daw_note_length_type;
extern const DAW_DEVICE_TYPE daw_pitch_type;
extern const DAW_DEVICE_TYPE daw_random_type;
extern const DAW_DEVICE_TYPE daw_scale_fx_type;
extern const DAW_DEVICE_TYPE daw_velocity_type;
/* MIDI Out (m4a, midi_out.c): its notes and controllers to a port of the
 * hardware's on a channel, its notes passed on */
extern const DAW_DEVICE_TYPE daw_midi_out_type;
/* not offered: the plan's own, where a MIDI Effect Rack's chains meet --
 * every note in goes out as it came */
extern const DAW_DEVICE_TYPE daw_notes_type;

/* --- shared (midifx.c) -------------------------------------------------- */

/* the synced rates (1/1 .. 1/64, the triplets), their lengths in ticks */
#define DAW_MFX_RATES 12
extern const char *const daw_mfx_rate_labels[DAW_MFX_RATES];
extern const int64_t daw_mfx_rate_ticks[DAW_MFX_RATES];

/* a tick's frames at the transport's tempo (120 BPM without one) */
double daw_mfx_tick_frames(const DAW_TRANSPORT *transport, uint32_t rate);

/* xorshift64: the same numbers from the same seed (a render's bits) */
uint32_t daw_mfx_rand(uint64_t *state);
/* 0 <= x < 1 */
float daw_mfx_unit(uint64_t *state);

/* a pitch steps away from p: semitones, or the song's scale's degrees
 * (in_scale; the transport's key, chromatic without one); -1 past 0..127 */
int daw_mfx_step(const DAW_TRANSPORT *transport, int p, int steps,
                 int in_scale);

/* the output pitches sounding, by how many inputs hold each: an on
 * always goes out (a second one retriggers), an off only with the last */
typedef struct {
  uint8_t n[128];
  uint32_t id[128]; /* the note id its latest on carried */
} DAW_MFX_SOUNDING;

/* an on carrying id (its source note's), the off after it its latest's */
void daw_mfx_on(DAW_MFX_SOUNDING *mfx_sounding, DAW_NOTES *out, uint32_t at,
                uint8_t pitch, float velocity, uint32_t id);
void daw_mfx_off(DAW_MFX_SOUNDING *mfx_sounding, DAW_NOTES *out, uint32_t at,
                 uint8_t pitch, float velocity);

/* notes timed later on a device's own clock (frames since it began): a
 * strum's, an off after a length */
#define DAW_MFX_LATER 128
typedef struct {
  int64_t at;
  DAW_NOTE_EVENT ev;
  uint8_t src; /* the input pitch it came from */
} DAW_MFX_EVENT;

typedef struct {
  DAW_MFX_EVENT ev[DAW_MFX_LATER];
  uint32_t n;
} DAW_MFX_LATER_Q;

/* 0 when it's full */
int daw_mfx_later(DAW_MFX_LATER_Q *queue, int64_t at, DAW_NOTE_EVENT event,
                  uint8_t src);
/* the first queued note on of pitch from src out, unplayed; 0 none */
int daw_mfx_cancel(DAW_MFX_LATER_Q *queue, uint8_t src, uint8_t pitch);
/* the earliest due by `to` out of the queue into *event (the first put of
 * those at the same frame); 0 none */
int daw_mfx_next(DAW_MFX_LATER_Q *queue, int64_t to, DAW_MFX_EVENT *event);

/* the block walked: param() and note() at their offsets (changes before
 * notes at the same one), due() first with each note's offset and at the
 * end with the block's last -- the device's own events up to and at it */
typedef struct {
  void (*param)(void *state, uint32_t index, float value);
  void (*note)(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
               DAW_NOTES *out);
  void (*due)(void *state, uint32_t to, DAW_NOTES *out); /* NULL: none */
} DAW_MFX_SPLIT;

void daw_mfx_walk(void *state, const DAW_PROCESS *proc,
                  const DAW_MFX_SPLIT *mfx_split);

#endif
