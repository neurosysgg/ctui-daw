#ifndef DAW_LATENCY_H
#define DAW_LATENCY_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* The round trip measured (d4b's `ctui-daw latency`): clicks played out
 * of the driver's outputs, an input listened to -- a cable from the
 * interface's output to its input, or a microphone at the speaker --,
 * each click found again in what came back. What it took, less what
 * the graph reports (out + in), is the manual offset a take is shifted
 * by besides (config.json's record_offset_ms).
 *
 * A click is a few frames of a square at -6 dB (broadband: what an
 * interface's filters leave of it still rises at once); one is found
 * where the input first reaches half the loudest it got in the click's
 * window, if that stands well clear of the noise before it. */

typedef struct {
  uint32_t rate, every, clicks; /* a click each `every` frames */
  atomic_int go;                /* the UI's: start counting from the next
                                 * cycle (the links made) */
  /* the realtime side's */
  uint64_t t; /* frames since go */
  float *in;  /* every input frame of the run: clicks * every */
  atomic_int done;
} DAW_LATENCY;

/* clicks of them a beat (rate / 2) apart; 0 out of memory */
int daw_latency_init(DAW_LATENCY *latency, uint32_t rate, uint32_t clicks);
void daw_latency_fini(DAW_LATENCY *latency);

/* realtime: a cycle -- out (interleaved stereo) overwritten, in (NULL
 * silent) kept */
void daw_latency_cycle(DAW_LATENCY *latency, float *out, uint32_t frames,
                       const float *in);

typedef struct {
  uint32_t heard; /* clicks found */
  int64_t frames; /* the round trip: their median */
  int64_t spread; /* the longest less the shortest */
} DAW_LATENCY_RESULT;

/* after done */
DAW_LATENCY_RESULT daw_latency_result(const DAW_LATENCY *latency);

#endif
