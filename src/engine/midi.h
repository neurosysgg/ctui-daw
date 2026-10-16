#ifndef DAW_MIDI_H
#define DAW_MIDI_H

#include <stddef.h>
#include <stdint.h>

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

typedef struct {
  uint32_t offset; /* frames into the cycle */
  uint8_t kind;    /* DAW_MIDI_KIND */
  uint8_t channel; /* 0-15 */
  uint8_t data1;   /* the note, the controller, the program */
  float value;     /* a velocity, a controller, a pressure: 0..1 */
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

#endif
