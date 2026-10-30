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

DAW_STREAMER *daw_streamer_new(DAW_STREAMS *s) {
  DAW_STREAMER *r = calloc(1, sizeof(*r));
  if (r) {
    r->s = s;
  }
  return r;
}

/* the slot's file open at its start; the file's end marked at once when
 * it won't open or seek */
static int open_slot(DAW_STREAMER *r, int i) {
  DAW_STREAM_SLOT *sl = &r->s->slot[i];
  r->opened[i] = 1;
  char err[256];
  DAW_AUDIO_FILE *f = daw_audio_open(sl->sample->path, NULL, err, sizeof err);
  int ok = f != NULL;
  if (ok && !sl->back && sl->start && !daw_audio_seek(f, sl->start)) {
    /* no seek: read up to it */
    float skip[CHUNK * 2];
    uint64_t left = sl->start;
    while (ok && left) {
      size_t n = left < CHUNK ? (size_t)left : CHUNK;
      ok = daw_audio_read(f, skip, n) == n;
      left -= n;
    }
  }
  if (!ok) {
    daw_audio_close(f);
    atomic_store_explicit(&sl->eof, 1, memory_order_release);
    return 0;
  }
  r->file[i] = f;
  return 1;
}

/* want frames of a slot's mirror from written on into dst, the file's
 * read backwards; what it gave */
static size_t read_back(DAW_AUDIO_FILE *f, const DAW_STREAM_SLOT *sl,
                        uint64_t written, float *dst, size_t want) {
  const uint64_t total = sl->sample->total, m = sl->start + written;
  if (m >= total) {
    return 0;
  }
  want = total - m < want ? (size_t)(total - m) : want;
  if (!daw_audio_seek(f, total - m - want)) {
    return 0;
  }
  const size_t got = daw_audio_read(f, dst, want);
  if (got < want) {
    return 0;
  }
  const uint32_t ch = sl->sample->channels;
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
static int fill_slot(DAW_STREAMER *r, int i) {
  DAW_STREAM_SLOT *sl = &r->s->slot[i];
  if (atomic_load_explicit(&sl->eof, memory_order_relaxed)) {
    return 0;
  }
  if (!r->file[i] && (r->opened[i] || !open_slot(r, i))) {
    return 0;
  }
  const uint32_t ch = sl->sample->channels;
  uint64_t written = atomic_load_explicit(&sl->written, memory_order_relaxed);
  int any = 0;
  for (;;) {
    const uint64_t read = atomic_load_explicit(&sl->read, memory_order_acquire);
    const uint64_t space = DAW_STREAM_RING - (written - read);
    if (space == 0 || atomic_load_explicit(&sl->state, memory_order_acquire) !=
                          DAW_SLOT_CLAIMED) {
      break;
    }
    /* up to the ring's wrap, a chunk at most */
    const uint64_t at = written % DAW_STREAM_RING;
    uint64_t want = DAW_STREAM_RING - at;
    want = want < space ? want : space;
    want = want < CHUNK ? want : CHUNK;
    float *to = sl->ring + at * ch;
    size_t got = sl->back ? read_back(r->file[i], sl, written, to, (size_t)want)
                          : daw_audio_read(r->file[i], to, (size_t)want);
    written += got;
    atomic_store_explicit(&sl->written, written, memory_order_release);
    any |= got > 0;
    if (got < want) {
      atomic_store_explicit(&sl->eof, 1, memory_order_release);
      break;
    }
  }
  return any;
}

static int pass(DAW_STREAMER *r) {
  int any = 0;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    DAW_STREAM_SLOT *sl = &r->s->slot[i];
    uint32_t st = atomic_load_explicit(&sl->state, memory_order_acquire);
    if (st == DAW_SLOT_RELEASED) {
      daw_audio_close(r->file[i]);
      r->file[i] = NULL;
      r->opened[i] = 0;
      atomic_store_explicit(&sl->state, DAW_SLOT_FREE, memory_order_release);
      any = 1;
    } else if (st == DAW_SLOT_CLAIMED) {
      any |= fill_slot(r, i);
    }
  }
  return any;
}

void daw_streamer_pump(DAW_STREAMER *r) {
  while (pass(r)) {
  }
}

void daw_streamer_pump_cb(void *user) { daw_streamer_pump(user); }

static void *run(void *arg) {
  DAW_STREAMER *r = arg;
  const struct timespec nap = {0, 2 * 1000 * 1000};
  while (!atomic_load_explicit(&r->stop, memory_order_relaxed)) {
    if (!pass(r)) {
      nanosleep(&nap, NULL);
    }
  }
  return NULL;
}

int daw_streamer_start(DAW_STREAMER *r) {
  if (r->running) {
    return 1;
  }
  r->running = pthread_create(&r->thread, NULL, run, r) == 0;
  return r->running;
}

void daw_streamer_free(DAW_STREAMER *r) {
  if (!r) {
    return;
  }
  if (r->running) {
    atomic_store(&r->stop, 1);
    pthread_join(r->thread, NULL);
  }
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    daw_audio_close(r->file[i]);
  }
  free(r);
}
