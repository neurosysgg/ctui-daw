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
  DAW_MIDI_SYSEX,         /* m5: data, len -- F0 .. F7, both there */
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
  /* a SysEx's bytes and how many (m5): its decoder's caller's, for the
   * cycle (the driver's) */
  uint32_t len;
  const uint8_t *data;
} DAW_MIDI_EVENT;

/* the controllers the engine acts on */
#define DAW_MIDI_CC_SUSTAIN 64
#define DAW_MIDI_CC_ALL_SOUND_OFF 120
#define DAW_MIDI_CC_ALL_NOTES_OFF 123

/* the messages in `len` bytes, each at offset, into out (max of them); how
 * many. *status carries running status from one call to the next (0 to
 * begin). */
size_t daw_midi_from_bytes(const uint8_t *bytes, size_t len, uint32_t offset,
                           uint8_t *status, DAW_MIDI_EVENT *out, size_t max);
/* the same for `count` 32-bit words of packets */
size_t daw_midi_from_ump(const uint32_t *w, size_t count, uint32_t offset,
                         DAW_MIDI_EVENT *out, size_t max);

/* --- SysEx (m5) ----------------------------------------------------------
 * A message F0, its data (7-bit bytes), F7: at most DAW_MIDI_SYSEX_MAX
 * bytes. Coming in it's assembled across calls -- a long one comes a
 * buffer or a packet at a time, real-time bytes inside it -- a port's
 * state each (DAW_MIDI_IN). One cut short by another status byte, or
 * longer than the most, is dropped. */
#define DAW_MIDI_SYSEX_MAX 65536
/* the most of one a cycle sends (F0, 42 packets' data, F7:
 * DAW_ENGINE_MIDI_OUT's pieces) */
#define DAW_MIDI_SYSEX_PIECE 254

typedef struct {
  uint8_t status; /* MIDI 1.0's running status */
  uint32_t len;   /* the SysEx being assembled: its bytes so far (0 none) */
  int over;       /* past DAW_MIDI_SYSEX_MAX: dropped at its end */
  uint8_t buf[DAW_MIDI_SYSEX_MAX];
} DAW_MIDI_IN;

/* the same as daw_midi_from_bytes / _from_ump, `midi_in`'s state carried --
 * and a SysEx that ends in them a DAW_MIDI_SYSEX event, at the offset,
 * its bytes copied into `sysex` at *sx_used (moved on; no room in cap: the
 * message dropped) */
size_t daw_midi_in_bytes(DAW_MIDI_IN *midi_in, const uint8_t *bytes, size_t len,
                         uint32_t offset, DAW_MIDI_EVENT *out, size_t max,
                         uint8_t *sysex, size_t cap, size_t *sx_used);
size_t daw_midi_in_ump(DAW_MIDI_IN *midi_in, const uint32_t *w, size_t count,
                       uint32_t offset, DAW_MIDI_EVENT *out, size_t max,
                       uint8_t *sysex, size_t cap, size_t *sx_used);

/* whether `bytes` (`len` of them) is one SysEx: F0, data, F7 */
int daw_midi_sysex_ok(const uint8_t *bytes, size_t len);

/* a SysEx's piece as UMP's 7-bit SysEx packets (type 3, group 0: two
 * words each, six data bytes at most) into w (max words); how many words
 * (0: it doesn't fit). A piece is a whole message or a part of one: F0
 * first if it starts one, F7 last if it ends it, its data cut in sixes
 * but for the last (what the engine sends, daw_engine_midi_out) -- the
 * packets' status from them (complete, start, continue, end). */
size_t daw_midi_sysex_ump(const uint8_t *bytes, size_t len, uint32_t *w,
                          size_t max);

/* --- RPN / NRPN coming in ------------------------------------------------
 * A channel's parameter number (CC 101 / 100 an RPN's MSB / LSB, 99 / 98
 * an NRPN's) and its data entry (CC 6 the MSB, 38 the LSB) put together
 * as one DAW_EV_RPN / DAW_EV_NRPN: what live input and a MIDI file give a
 * clip's lane. The number CCs are the state's alone; a data entry with
 * none selected (never, or the null one, 127 / 127) is a CC as it came.
 * The MSB is a value whose LSB is 0 (MIDI 1.0's 14-bit controllers), an
 * LSB after it the whole value. The increment / decrement CCs (96, 97)
 * stay CCs. A channel's state, zeroed: none selected. */
typedef struct {
  uint8_t msb[2], lsb[2]; /* [0] the RPN's, [1] the NRPN's */
  uint8_t on;             /* the one selected last: 1 RPN, 2 NRPN, 0 none */
  uint8_t data;           /* the data entry's MSB */
} DAW_MIDI_PARAM;

enum {
  DAW_MIDI_PARAM_CC,    /* not the state's: the CC as it came */
  DAW_MIDI_PARAM_TAKEN, /* a number's part: nothing to send */
  DAW_MIDI_PARAM_EVENT, /* *ev the parameter's value (channel 0, id 0) */
};
/* CC cc of value v (0..127) on p's channel: DAW_MIDI_PARAM_* */
int daw_midi_param_in(DAW_MIDI_PARAM *midi_param, uint8_t cc, uint8_t v,
                      DAW_CTL_EVENT *event);

/* --- going out (m4) ------------------------------------------------------
 * The events back into MIDI 1.0's bytes, for a port (MIDI Out's): a
 * message at most 3 bytes; an event a few messages (a 14-bit controller
 * its MSB then its LSB, an RPN or NRPN its number then its data entry, a
 * data entry CC of its own (6, 38, 96, 97) the null RPN first, a program
 * its bank select first). Values rounded to their bits: a 7-bit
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
size_t daw_midi_note_bytes(const DAW_NOTE_EVENT *event, uint8_t channel,
                           DAW_MIDI_MSG *out);
/* `event` on channel (its own ignored) into out (DAW_MIDI_MSGS); how many -- 0
 * for a SysEx (m5) or a number past its kind's */
size_t daw_midi_ctl_bytes(const DAW_CTL_EVENT *event, uint8_t channel,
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
/* a song position message at sixteenth `sixteenths` (clamped to 14 bits) */
DAW_MIDI_MSG daw_midi_song_position(int64_t sixteenths);
/* a message of at most 3 bytes as a MIDI 1.0 packet of group 0: a
 * channel voice one's (type 2), a system one's (type 1: the clock, the
 * song position); 0 for what isn't one (SysEx's are m5's) */
uint32_t daw_midi_ump_word(const uint8_t *bytes, uint8_t len);

#endif
