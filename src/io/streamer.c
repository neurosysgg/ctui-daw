#define _POSIX_C_SOURCE 200809L

#include "streamer.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio.h"

#define CHUNK 8192 /* frames a read takes at most */

struct DAW_STREAMER {
  DAW_STREAMS *s;
  DAW_AUDIO_FILE *file[DAW_STREAM_SLOTS]; /* a claimed slot's, open */
  int opened[DAW_STREAM_SLOTS];           /* tried (a failed open: once) */
  pthread_t thread;
  int running;
  _Atomic int stop;
};

DAW_STREAMER *daw_streamer_new(DAW_STREAMS *streams) {
  DAW_STREAMER *streamer = calloc(1, sizeof(*streamer));
  if (streamer) {
    streamer->s = streams;
  }

  return streamer;
}

/* the slot's file open at its start; the file's end marked at once when
 * it won't open or seek */
static int open_slot(DAW_STREAMER *streamer, int i) {
  DAW_STREAM_SLOT *slot = &streamer->s->slot[i];
  streamer->opened[i] = 1;
  char err[256];
  DAW_AUDIO_FILE *audio =
      daw_audio_open(slot->sample->path, NULL, err, sizeof err);
  int ok = audio != NULL;

  if (ok && !slot->back && slot->start && !daw_audio_seek(audio, slot->start)) {
    /* no seek: read up to it */
    float skip[CHUNK * 2];
    uint64_t left = slot->start;

    while (ok && left) {
      size_t part = left < CHUNK ? (size_t)left : CHUNK;
      ok = daw_audio_read(audio, skip, part) == part;
      left -= part;
    }
  }

  if (!ok) {
    daw_audio_close(audio);
    atomic_store_explicit(&slot->eof, 1, memory_order_release);
    return 0;
  }

  streamer->file[i] = audio;
  return 1;
}

/* want frames of a slot's mirror from written on into dst, the file's
 * read backwards; what it gave */
static size_t read_back(DAW_AUDIO_FILE *audio, const DAW_STREAM_SLOT *slot,
                        uint64_t written, float *dst, size_t want) {
  const uint64_t total = slot->sample->total;
  const uint64_t count = slot->start + written;

  if (count >= total) {
    return 0;
  }

  want = total - count < want ? (size_t)(total - count) : want;
  if (!daw_audio_seek(audio, total - count - want)) {
    return 0;
  }

  const size_t got = daw_audio_read(audio, dst, want);
  if (got < want) {
    return 0;
  }

  const uint32_t ch = slot->sample->channels;
  for (size_t a = 0, b = want - 1; a < b; a++, b--) {
    for (uint32_t c = 0; c < ch; c++) {
      const float t = dst[a * ch + c];
      dst[a * ch + c] = dst[b * ch + c];
      dst[b * ch + c] = t;
    }
  }

  return want;
}

/* as much as fits into the slot's ring; 1 if anything was read */
static int fill_slot(DAW_STREAMER *streamer, int i) {
  DAW_STREAM_SLOT *slot = &streamer->s->slot[i];
  if (atomic_load_explicit(&slot->eof, memory_order_relaxed)) {
    return 0;
  }

  if (!streamer->file[i] && (streamer->opened[i] || !open_slot(streamer, i))) {
    return 0;
  }

  const uint32_t ch = slot->sample->channels;
  uint64_t written = atomic_load_explicit(&slot->written, memory_order_relaxed);
  int any = 0;

  for (;;) {
    const uint64_t read =
        atomic_load_explicit(&slot->read, memory_order_acquire);
    const uint64_t space = DAW_STREAM_RING - (written - read);

    if (space == 0 ||
        atomic_load_explicit(&slot->state, memory_order_acquire) !=
            DAW_SLOT_CLAIMED) {
      break;
    }

    /* up to the ring's wrap, a chunk at most */
    const uint64_t at = written % DAW_STREAM_RING;
    uint64_t want = DAW_STREAM_RING - at;

    want = want < space ? want : space;
    want = want < CHUNK ? want : CHUNK;
    float *to = slot->ring + at * ch;
    size_t got =
        slot->back
            ? read_back(streamer->file[i], slot, written, to, (size_t)want)
            : daw_audio_read(streamer->file[i], to, (size_t)want);

    written += got;
    atomic_store_explicit(&slot->written, written, memory_order_release);
    any |= got > 0;

    if (got < want) {
      atomic_store_explicit(&slot->eof, 1, memory_order_release);
      break;
    }
  }

  return any;
}

static int pass(DAW_STREAMER *streamer) {
  int any = 0;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    DAW_STREAM_SLOT *slot = &streamer->s->slot[i];
    uint32_t st = atomic_load_explicit(&slot->state, memory_order_acquire);

    if (st == DAW_SLOT_RELEASED) {
      daw_audio_close(streamer->file[i]);
      streamer->file[i] = NULL;
      streamer->opened[i] = 0;
      atomic_store_explicit(&slot->state, DAW_SLOT_FREE, memory_order_release);
      any = 1;
    }

    else if (st == DAW_SLOT_CLAIMED) {
      any |= fill_slot(streamer, i);
    }
  }

  return any;
}

void daw_streamer_pump(DAW_STREAMER *streamer) {
  while (pass(streamer)) {
  }
}

void daw_streamer_pump_cb(void *user) { daw_streamer_pump(user); }

static void *run(void *arg) {
  DAW_STREAMER *streamer = arg;
  const struct timespec nap = {0, 2 * 1000 * 1000};

  while (!atomic_load_explicit(&streamer->stop, memory_order_relaxed)) {
    if (!pass(streamer)) {
      nanosleep(&nap, NULL);
    }
  }

  return NULL;
}

int daw_streamer_start(DAW_STREAMER *streamer) {
  if (streamer->running) {
    return 1;
  }

  streamer->running =
      pthread_create(&streamer->thread, NULL, run, streamer) == 0;
  return streamer->running;
}

void daw_streamer_free(DAW_STREAMER *streamer) {
  if (!streamer) {
    return;
  }

  if (streamer->running) {
    atomic_store(&streamer->stop, 1);
    pthread_join(streamer->thread, NULL);
  }

  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    daw_audio_close(streamer->file[i]);
  }

  free(streamer);
}
