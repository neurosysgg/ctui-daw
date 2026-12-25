#include "scale.h"

#include <strings.h>

const DAW_KEY_SCALE daw_scales[DAW_SCALES] = {
    {"Chromatic", 0xfff},
    {"Major", 0xab5},            /* 0 2 4 5 7 9 11 */
    {"Minor", 0x5ad},            /* 0 2 3 5 7 8 10 */
    {"Dorian", 0x6ad},           /* 0 2 3 5 7 9 10 */
    {"Mixolydian", 0x6b5},       /* 0 2 4 5 7 9 10 */
    {"Lydian", 0xad5},           /* 0 2 4 6 7 9 11 */
    {"Phrygian", 0x5ab},         /* 0 1 3 5 7 8 10 */
    {"Locrian", 0x56b},          /* 0 1 3 5 6 8 10 */
    {"Harmonic Minor", 0x9ad},   /* 0 2 3 5 7 8 11 */
    {"Melodic Minor", 0xaad},    /* 0 2 3 5 7 9 11 */
    {"Major Pentatonic", 0x295}, /* 0 2 4 7 9 */
    {"Minor Pentatonic", 0x4a9}, /* 0 3 5 7 10 */
    {"Blues", 0x4e9},            /* 0 3 5 6 7 10 */
    {"Whole Tone", 0x555},       /* 0 2 4 6 8 10 */
    {"Diminished", 0xb6d},       /* 0 2 3 5 6 8 9 11 */
};

int daw_scale_find(const char *name) {
  for (int i = 0; i < DAW_SCALES; i++) {
    if (!strcasecmp(name, daw_scales[i].name)) {
      return i;
    }
  }

  return -1;
}

const char *daw_key_name(int root) {
  static const char *const N[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                  "F#", "G",  "G#", "A",  "A#", "B"};
  return N[((root % 12) + 12) % 12];
}

int daw_scale_in(int root, int scale, int pitch) {
  if (scale <= 0 || scale >= DAW_SCALES) {
    return 1;
  }

  const int i = (((pitch - root) % 12) + 12) % 12;
  return (daw_scales[scale].mask >> i) & 1;
}

int daw_scale_snap(int root, int scale, int pitch, int dir) {
  for (int d = 0; d < 12; d++) {
    const int lo = pitch - d;
    const int hi = pitch + d;

    if (dir <= 0 && lo >= 0 && lo <= 127 && daw_scale_in(root, scale, lo)) {
      return lo;
    }

    if (dir >= 0 && hi >= 0 && hi <= 127 && daw_scale_in(root, scale, hi)) {
      return hi;
    }
  }

  return -1;
}

int daw_scale_step(int root, int scale, int pitch, int steps) {
  const int dir = steps < 0 ? -1 : 1;
  for (int k = steps < 0 ? -steps : steps; k > 0 && pitch >= 0; k--) {
    pitch = daw_scale_snap(root, scale, pitch + dir, dir);
  }

  return pitch;
}
