#ifndef DAW_IRGEN_H
#define DAW_IRGEN_H

#include <stddef.h>
#include <stdint.h>

/* The factory impulse responses (d12; the user's call: generated, not
 * shipped -- a real room's responses are someone's recordings): rooms,
 * halls and a cathedral (early reflections over a tail of noise decaying
 * per band: lows longer, highs shorter), plates (dense at once, bright),
 * a spring (an echo train through a chain of allpasses: its chirps),
 * guitar and bass cabinets (an impulse through a speaker's curve), a
 * gated one and a flutter tunnel. Deterministic: the same samples
 * everywhere (the noise is our own, the arithmetic c-µdsp's), so the
 * files written from them are too. import/impulses.c writes them. */

typedef struct {
  const char *name;  /* "Halls/Large Hall": a folder and a file's name */
  uint32_t channels; /* 1, 2, or 4 (true stereo: LL, LR, RL, RR) */
  float seconds;
} DAW_IRGEN_INFO;

size_t daw_irgen_count(void);
const DAW_IRGEN_INFO *daw_irgen_at(size_t i);

/* response i at rate into a malloc'd buffer (its frames interleaved, the
 * frames in *frames), peaking at -1 dBFS; NULL out of memory */
float *daw_irgen_render(size_t i, uint32_t rate, uint32_t *frames);

#endif
