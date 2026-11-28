#ifndef DAW_MIDI_H
#define DAW_MIDI_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"

/* MIDI coming in, decoded: what a driver hands the engine each cycle
 * (src/io/driver.h) and the engine hands back to the screen. From the
 * wire's two forms: MIDI 1.0 bytes (running status, real-time bytes
 * between, SysEx skipped) and Universal MIDI Packets -- MIDI 1.0 channel
 * voice (type 2) and MIDI 2.0's (type 4: 16-bit velocities, 32-bit
 * controllers), the rest skipped by its size. A note on with velocity 0
 * (MIDI 1.0's way) is a note off. */

typedef enum {
  DAW_MIDI_NOTE_OFF,
  DAW_MIDI_NOTE_ON,
  DAW_MIDI_POLY_PRESSURE, /* data1 the note */
  DAW_MIDI_CC,            /* data1 the controller */
  DAW_MIDI_PROGRAM,       /* data1 the program */
  DAW_MIDI_PRESSURE,      /* the channel's */
  DAW_MIDI_BEND,          /* value -1..1 */
} DAW_MIDI_KIND;

/* the input slots a driver tags MIDI with (m3): a port the patch names
 * comes in on its slot, 1..DAW_MIDI_IN_SLOTS; every other port on 0 */
#define DAW_MIDI_IN_SLOTS 8

typedef struct {
  uint32_t offset; /* frames into the cycle */
  uint8_t kind;    /* DAW_MIDI_KIND */
  uint8_t channel; /* 0-15 */
  uint8_t data1;   /* the note, the controller, the program */
  float value;     /* a velocity, a controller, a pressure: 0..1 */
  uint8_t port;    /* the input slot it came in on (0: a port unnamed) */
} DAW_MIDI_EVENT;

/* the controllers the engine acts on */
#define DAW_MIDI_CC_SUSTAIN 64
#define DAW_MIDI_CC_ALL_SOUND_OFF 120
#define DAW_MIDI_CC_ALL_NOTES_OFF 123

/* the messages in n bytes, each at offset, into out (max of them); how
 * many. *status carries running status from one call to the next (0 to
 * begin). */
size_t daw_midi_from_bytes(const uint8_t *b, size_t n, uint32_t offset,
                           uint8_t *status, DAW_MIDI_EVENT *out, size_t max);
/* the same for n 32-bit words of packets */
size_t daw_midi_from_ump(const uint32_t *w, size_t n, uint32_t offset,
                         DAW_MIDI_EVENT *out, size_t max);

/* --- going out (m4) ------------------------------------------------------
 * The events back into MIDI 1.0's bytes, for a port (MIDI Out's): a
 * message at most 3 bytes; an event a few messages (a 14-bit controller
 * its MSB then its LSB, an RPN or NRPN its number then its data entry, a
 * program its bank select first). Values rounded to their bits: a 7-bit
 * one's n / 127, a 14-bit one's n / 16383, a bend's -1..1 over -8192 ..
 * 8191 (the decoder's). */

typedef struct {
  uint8_t len; /* 1..3 */
  uint8_t b[3];
} DAW_MIDI_MSG;

/* the most messages an event becomes (an RPN: 101, 100, 6, 38) */
#define DAW_MIDI_MSGS 4

/* a note on (velocity at least 1: 0 is an off) or off (velocity 0: the
 * spec's 64, "none") on channel (0-15); DAW_NOTE_CHOKE makes none: 0,
 * else 1 */
size_t daw_midi_note_bytes(const DAW_NOTE_EVENT *ev, uint8_t channel,
                           DAW_MIDI_MSG *out);
/* ev on channel (its own ignored) into out (DAW_MIDI_MSGS); how many -- 0
 * for a SysEx (m5) or a number past its kind's */
size_t daw_midi_ctl_bytes(const DAW_CTL_EVENT *ev, uint8_t channel,
                          DAW_MIDI_MSG *out);

/* the clock's (m4b): 24 clocks a quarter note, start (from the song's
 * first beat), continue (from the song position), stop, and the song
 * position itself -- sixteenth notes from the start, 14 bits */
#define DAW_MIDI_CLOCK 0xf8
#define DAW_MIDI_START 0xfa
#define DAW_MIDI_CONTINUE 0xfb
#define DAW_MIDI_STOP 0xfc
#define DAW_MIDI_SONG_POSITION 0xf2
#define DAW_MIDI_CLOCKS_QN 24
/* a song position message at sixteenth n (clamped to 14 bits) */
DAW_MIDI_MSG daw_midi_song_position(int64_t n);
/* a message of at most 3 bytes as a MIDI 1.0 packet of group 0: a
 * channel voice one's (type 2), a system one's (type 1: the clock, the
 * song position); 0 for what isn't one (SysEx's are m5's) */
uint32_t daw_midi_ump_word(const uint8_t *b, uint8_t len);

#endif
