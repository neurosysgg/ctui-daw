#ifndef DAW_SEQLOCK_H
#define DAW_SEQLOCK_H

#include <sched.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* One writer's latest value for one reader, never blocking the writer:
 * the realtime thread's state (the playhead, xruns, load) for the UI.
 * A seqlock, with Boehm's fence-free variant ("Can
 * Seqlocks Get Along With Programming Language Memory Models?"): the
 * words stored with release (none lands before the odd seq) and loaded
 * with acquire (the second look at seq can't move before them) -- plain
 * moves on x86, and what ThreadSanitizer can follow, which fences it
 * can't. The reader retries while it caught the writer mid-copy. The
 * value is a struct of 4-byte-aligned words. */

typedef struct {
  atomic_uint seq; /* odd: a write in progress */
  size_t size;
  uint32_t *data; /* size bytes, the caller's */
} DAW_SEQLOCK;

static inline void daw_seqlock_init(DAW_SEQLOCK *lock, void *storage,
                                    size_t size) {
  atomic_init(&lock->seq, 0);
  lock->size = size;
  lock->data = storage;
}

static inline void daw_seqlock_write(DAW_SEQLOCK *lock, const void *value) {
  unsigned seq = atomic_load_explicit(&lock->seq, memory_order_relaxed);
  atomic_store_explicit(&lock->seq, seq + 1, memory_order_relaxed);

  for (size_t i = 0; i < lock->size / 4; i++) {
    uint32_t w;
    memcpy(&w, (const unsigned char *)value + i * 4, 4);
    __atomic_store_n(&lock->data[i], w, __ATOMIC_RELEASE);
  }

  atomic_store_explicit(&lock->seq, seq + 2, memory_order_release);
}

/* 0 if nothing was written yet (out untouched) */
static inline int daw_seqlock_read(DAW_SEQLOCK *lock, void *out) {
  for (int spins = 0;; spins++) {
    if (spins >= 64) {
      spins = 0;
      sched_yield(); /* the writer was preempted mid-copy */
    }

    unsigned before = atomic_load_explicit(&lock->seq, memory_order_acquire);
    if (before & 1u) {
      continue;
    }

    if (before == 0) {
      return 0;
    }

    for (size_t i = 0; i < lock->size / 4; i++) {
      uint32_t w = __atomic_load_n(&lock->data[i], __ATOMIC_ACQUIRE);
      memcpy((unsigned char *)out + i * 4, &w, 4);
    }

    if (atomic_load_explicit(&lock->seq, memory_order_relaxed) == before) {
      return 1;
    }
  }
}

#endif
