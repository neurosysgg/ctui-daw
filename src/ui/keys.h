#ifndef DAW_UI_KEYS_H
#define DAW_UI_KEYS_H

#include <stddef.h>
#include <stdint.h>

/* The computer keyboard as a MIDI keyboard, Ableton's layout: the home
 * row the white keys from A (C), the row above the black ones (W C#, E
 * D#, T F#, ...), Z / X an octave down / up, C / V the velocity. Keys are
 * taken by their place on a US layout (kitty's base layout key, so a
 * German Y plays where Z is), lower case: shift isn't a note.
 *
 * A key remembers the note it started, so a release ends that note even
 * after the octave moved, and a repeat (or a second press without a
 * release in between) starts nothing. */

#define DAW_KEYS_HELD 16

typedef struct {
  int octave;   /* Ableton's naming, C3 = MIDI 60: -2..8 */
  int velocity; /* 1..127 */
  struct {
    uint32_t key;
    uint8_t pitch;
  } held[DAW_KEYS_HELD];
  int n_held;
} DAW_KEYS;

void daw_keys_init(DAW_KEYS *keys);

/* the semitones above the octave's C key plays, or -1 for none */
int daw_keys_offset(uint32_t key);

/* key pressed: 1 with the note to start in *pitch, 0 if it starts none
 * (no note key, held already, out of range, all slots taken) */
int daw_keys_press(DAW_KEYS *keys, uint32_t key, uint8_t *pitch);
/* key let go: 1 with the note it started, 0 if none */
int daw_keys_release(DAW_KEYS *keys, uint32_t key, uint8_t *pitch);

/* Z X C V: octave and velocity moved; 1 if key was one of them */
int daw_keys_command(DAW_KEYS *keys, uint32_t key);

/* "C3", "F#-1": a pitch's name */
void daw_keys_name(int pitch, char *buf, size_t len);

#endif
