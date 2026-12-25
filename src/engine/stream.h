#ifndef DAW_STREAM_H
#define DAW_STREAM_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "model.h"

/* Streaming from disk (d2e, decided): a sample longer than its
 * head in memory (DAW_SAMPLE.streamed) plays its head from there and the
 * rest from a slot's ring, which a reader outside the engine keeps ahead
 * of the voice (src/io/streamer.c: a thread live, a pump between the
 * offline render's blocks). This is the memory and the protocol only --
 * no I/O, no locks: the voice (realtime) and the reader each own their
 * side of every field.
 *
 *   FREE      the voice may claim it: takes it (TAKING, a compare-and-
 *             swap: voices on several threads claim at once), sets
 *             sample, start, the counts, then CLAIMED (release); the
 *             reader leaves a TAKING slot alone
 *   CLAIMED   the reader opens the file at start and fills the ring,
 *             written (release) after the frames; the voice reads below
 *             written and raises read (release) as it goes past frames
 *   RELEASED  the voice is done; the reader stops touching the ring,
 *             closes the file, then FREE (release) -- only then is it
 *             the voice side's again
 *
 * Frame f of the sample (f >= start) lives at (f - start) % RING of the
 * ring. The reader writes frames [start + written, start + read + RING):
 * a voice that needs a frame not written yet plays silence there and
 * counts an underrun.
 *
 * A slot claimed backwards (a reversed audio clip) holds the sample's
 * mirror: its frame f is the file's total - 1 - f, the rest as above, the
 * reader seeking back a chunk at a time. */

#define DAW_STREAM_SLOTS 64
#define DAW_STREAM_RING 32768 /* frames a slot holds ahead */

enum { DAW_SLOT_FREE, DAW_SLOT_CLAIMED, DAW_SLOT_RELEASED, DAW_SLOT_TAKING };

typedef struct {
  _Atomic uint32_t state;
  const DAW_SAMPLE *sample; /* the voice's, written while FREE */
  uint64_t start;           /* the first frame streamed (the head's end) */
  int back;                 /* the voice's: frames of the mirror */
  _Atomic uint64_t written; /* frames from start the reader wrote */
  _Atomic uint64_t read;    /* frames from start the voice is past */
  _Atomic uint32_t eof;     /* the file ended at start + written */
  float *ring;              /* DAW_STREAM_RING frames, the sample's channels */
} DAW_STREAM_SLOT;

typedef struct {
  DAW_STREAM_SLOT slot[DAW_STREAM_SLOTS];
  _Atomic uint32_t underruns; /* frames a voice needed and hadn't got */
  _Atomic uint32_t refused;   /* claims with every slot taken */
  float *rings;
} DAW_STREAMS;

/* the UI side's: the slots and their rings (two channels each); NULL out
 * of memory. Free after the realtime side and the reader stopped. */
DAW_STREAMS *daw_streams_new(void);
void daw_streams_free(DAW_STREAMS *streams);

/* realtime: a slot for `streams` from frame start on, -1 when none is free */
int daw_stream_claim(DAW_STREAMS *streams, const DAW_SAMPLE *sample,
                     uint64_t start);
/* the same in `sample`'s mirror (sample->total known) */
int daw_stream_claim_back(DAW_STREAMS *streams, const DAW_SAMPLE *sample,
                          uint64_t start);
void daw_stream_release(DAW_STREAMS *streams, int slot);

/* realtime: frames [from, from + count) of the slot's sample into out (its
 * channels per frame); what isn't written yet is silence (an underrun
 * unless the file ended). Returns the frames that were there. Frames
 * below from - 1 are let go (the cubic reads one back). */
uint32_t daw_stream_fetch(DAW_STREAMS *streams, int slot, uint64_t from,
                          uint32_t count, float *out);
/* realtime: the sample's frames once the reader found its end, else
 * UINT64_MAX */
uint64_t daw_stream_length(DAW_STREAMS *streams, int slot);

/* the host services a device instance may use (VST3's IHostApplication,
 * the little of it here): DAW_SETUP.host, NULL for none */
typedef struct DAW_HOST {
  DAW_STREAMS *streams; /* NULL: a streamed sample plays its head only */
  /* the offline render's: the reader's work done before each block, so
   * a render is the same bits as with every sample in memory */
  void (*pump)(void *user);
  void *pump_user;
  /* plugins in processes of their own (bridge.h): a bridged type's init
   * asks for its instance's helper, started and READY (the type is
   * setup->type; data the device's, as init got it), NULL if it won't start
   * -- the device then passes its input or is silent -- and its fini
   * lets it go. NULL: none (bridged devices are all silent) */
  struct DAW_BRIDGE *(*bridge_open)(void *user, const DAW_SETUP *setup,
                                    const void *data);
  void (*bridge_close)(void *user, struct DAW_BRIDGE *bridge);
  void *bridge_user;
  /* threads an offline render's ops run on (pool.h; notes/daw-threads.md
   * p2), NULL one; one render at a time on it */
  struct DAW_POOL *pool;
} DAW_HOST;

#endif
