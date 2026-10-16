#ifndef DAW_WAV_FIXTURE_H
#define DAW_WAV_FIXTURE_H

/* a mono 16-bit WAV written for a test: a sine at hz (0: silence of a
 * constant level), optionally with a smpl chunk's unity note (-1: none) */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void fx_u16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}

static void fx_u32(unsigned char *p, unsigned long v) {
  fx_u16(p, (unsigned)(v & 0xffff));
  fx_u16(p + 2, (unsigned)(v >> 16));
}

static int fx_wav(const char *path, unsigned rate, unsigned frames, double hz,
                  double level, int root) {
  FILE *f = fopen(path, "wb");
  if (!f) {
    return 0;
  }
  unsigned long data = frames * 2ul, smpl = root >= 0 ? 8 + 36 : 0;
  unsigned char h[44];
  memcpy(h, "RIFF", 4);
  fx_u32(h + 4, 36 + data + smpl);
  memcpy(h + 8, "WAVEfmt ", 8);
  fx_u32(h + 16, 16);
  fx_u16(h + 20, 1);
  fx_u16(h + 22, 1);
  fx_u32(h + 24, rate);
  fx_u32(h + 28, rate * 2ul);
  fx_u16(h + 32, 2);
  fx_u16(h + 34, 16);
  memcpy(h + 36, "data", 4);
  fx_u32(h + 40, data);
  fwrite(h, 1, 44, f);
  for (unsigned i = 0; i < frames; i++) {
    double x = hz > 0.0 ? level * sin(2.0 * M_PI * hz * i / rate) : level;
    long v = lround(x * 32767.0);
    unsigned char b[2];
    fx_u16(b, (unsigned)(v & 0xffff));
    fwrite(b, 1, 2, f);
  }
  if (root >= 0) {
    unsigned char s[44] = {0};
    memcpy(s, "smpl", 4);
    fx_u32(s + 4, 36);
    fx_u32(s + 8 + 12, (unsigned long)root);
    fwrite(s, 1, 44, f);
  }
  fclose(f);
  return 1;
}

static inline double fx_hz(int note) {
  return 440.0 * pow(2.0, (note - 69) / 12.0);
}

#endif
