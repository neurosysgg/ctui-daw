#ifndef DAW_MIDISEND_H
#define DAW_MIDISEND_H

#include <stdint.h>

#include "device.h"

/* What a device sending to hardware does with its block (m4a's MIDI Out,
 * m4c's External Instrument): the notes and controllers it gets out to
 * its port (the device's, DAW_DEVICE.port) as MIDI 1.0 on its channel.
 * At one offset: its parameters' changes, then the controllers, then the
 * offs, then the ons -- a note that only touches the next ends before it
 * starts; one that overlaps it (a TD-3's slide) ends after, as it came.
 * It keeps what it holds sounding, so a channel moved ends those notes on
 * the old one, and a choke (a stop's panic) ends them all. Realtime, no
 * allocation: the state is the device's. */

/* m7 e5b: MPE out. Off (as ever) the channel above; on, a zone (model.h's
 * DAW_MPE_LOWER: master channel 1, its notes on 2 up; DAW_MPE_UPPER:
 * master 16, its notes on 15 down) of `voices` note channels: each note on
 * one of its own (the free one given a note longest ago, else the one
 * with the fewest, oldest), its expressions (DAW_EV_EXPR by its id) that
 * channel's bend (over `bend` semitones), channel pressure and CC 74 --
 * the values it starts with sent just before its on, a value the channel
 * has already not sent again --, every other controller on the master
 * channel. The configuration (RPN 6 on the master, the notes' bend range
 * as RPN 0 on the first note channel) goes out when it's first on and
 * whenever it changes, what it held ended first. */
#define DAW_MIDISEND_NOTES 128

typedef struct {
  uint32_t id;
  uint8_t pitch, ch;
} DAW_MIDISEND_NOTE;

typedef struct {
  uint32_t rate;
  uint8_t channel; /* 0-15 */
  int32_t late;    /* frames: each message's trim (DAW_MIDI_OUT_AT's) */
  uint8_t held[128];
  /* MPE: the zone, its note channels and their bend range as sent (mpe
   * DAW_MPE_OFF: none), as set (want_), whether it's been sent */
  uint8_t mpe, voices, bend, told;
  uint8_t want_mpe, want_voices, want_bend;
  uint8_t on[16];      /* the notes each channel sounds */
  uint32_t stamp[16];  /* when each was last given or freed a note */
  uint32_t clock;      /* counts those */
  int16_t sent[16][3]; /* each channel's bend, pressure, CC 74 as sent
                        * (14 / 7 bits; -1 not yet) */
  uint32_t n_notes;
  DAW_MIDISEND_NOTE note[DAW_MIDISEND_NOTES];
} DAW_MIDISEND;

void daw_midisend_init(DAW_MIDISEND *sender, uint32_t rate);
/* the channel (1-16, as a parameter has it) and the trim (ms), set */
void daw_midisend_channel(DAW_MIDISEND *sender, float value);
void daw_midisend_late(DAW_MIDISEND *sender, float ms);
/* MPE's zone (DAW_MPE_*), note channels (1-15) or bend range (1-96
 * semitones), set: what changed goes out at the offset of the block's
 * parameter that set it (at the next block's start, set before one) */
enum { DAW_MIDISEND_ZONE, DAW_MIDISEND_VOICES, DAW_MIDISEND_BEND };
void daw_midisend_mpe(DAW_MIDISEND *sender, int what, float value);
/* the block `proc` (its midi_out, NULL: what it sends goes nowhere): a change
 * of parameter `channel` at its offset ends what it holds on the old
 * channel, every other parameter's goes to set(`state`, index, value) there;
 * the notes passed on into notes_out as they came (NULL: not) */
void daw_midisend_block(DAW_MIDISEND *sender, const DAW_PROCESS *proc,
                        uint32_t channel, void (*set)(void *, uint32_t, float),
                        void *state, DAW_NOTES *notes_out);

#endif
