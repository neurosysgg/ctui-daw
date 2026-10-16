#include "keys.h"

#include <stdio.h>

/* home row and the row above, from A: Ableton's computer MIDI keyboard */
static const struct {
  char key;
  int offset;
} MAP[] = {{'a', 0},  {'w', 1},  {'s', 2},  {'e', 3},  {'d', 4},  {'f', 5},
           {'t', 6},  {'g', 7},  {'y', 8},  {'h', 9},  {'u', 10}, {'j', 11},
           {'k', 12}, {'o', 13}, {'l', 14}, {'p', 15}, {';', 16}, {'\'', 17}};

void daw_keys_init(DAW_KEYS *k) {
  k->octave = 3;
  k->velocity = 100;
  k->n_held = 0;
}

int daw_keys_offset(uint32_t key) {
  for (size_t i = 0; i < sizeof MAP / sizeof *MAP; i++) {
    if ((uint32_t)(unsigned char)MAP[i].key == key) {
      return MAP[i].offset;
    }
  }
  return -1;
}

int daw_keys_press(DAW_KEYS *k, uint32_t key, uint8_t *pitch) {
  int off = daw_keys_offset(key);
  if (off < 0 || k->n_held == DAW_KEYS_HELD) {
    return 0;
  }
  for (int i = 0; i < k->n_held; i++) {
    if (k->held[i].key == key) {
      return 0;
    }
  }
  int p = 12 * (k->octave + 2) + off;
  if (p < 0 || p > 127) {
    return 0;
  }
  k->held[k->n_held].key = key;
  k->held[k->n_held].pitch = (uint8_t)p;
  k->n_held++;
  *pitch = (uint8_t)p;
  return 1;
}

int daw_keys_release(DAW_KEYS *k, uint32_t key, uint8_t *pitch) {
  for (int i = 0; i < k->n_held; i++) {
    if (k->held[i].key == key) {
      *pitch = k->held[i].pitch;
      k->held[i] = k->held[--k->n_held];
      return 1;
    }
  }
  return 0;
}

int daw_keys_command(DAW_KEYS *k, uint32_t key) {
  switch (key) {
  case 'z':
    k->octave = k->octave > -2 ? k->octave - 1 : k->octave;
    return 1;
  case 'x':
    k->octave = k->octave < 8 ? k->octave + 1 : k->octave;
    return 1;
  case 'c':
    k->velocity = k->velocity > 20 ? k->velocity - 20 : 1;
    return 1;
  case 'v':
    k->velocity = k->velocity == 1 ? 20 : k->velocity + 20;
    k->velocity = k->velocity > 127 ? 127 : k->velocity;
    return 1;
  default:
    return 0;
  }
}

void daw_keys_name(int pitch, char *buf, size_t len) {
  static const char *const NAMES[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
  int oct = pitch / 12 - 2;
  snprintf(buf, len, "%s%d", NAMES[((pitch % 12) + 12) % 12], oct);
}
