#ifndef DAW_FUTEX_H
#define DAW_FUTEX_H

/* Futexes on a word both processes map (the bridge's block: the DAW and
 * its plugins' helpers) -- shared, not FUTEX_PRIVATE. */

#include <errno.h>
#include <linux/futex.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* until *w isn't old, or timeout (NULL: none) passes, or a signal: 0
 * woken (or *w wasn't old to begin with), -1 timed out */
static inline int daw_futex_wait(_Atomic uint32_t *w, uint32_t old,
                                 const struct timespec *timeout) {
  long rc =
      syscall(SYS_futex, (uint32_t *)w, FUTEX_WAIT, old, timeout, NULL, 0);
  return rc == -1 && errno == ETIMEDOUT ? -1 : 0;
}

static inline void daw_futex_wake(_Atomic uint32_t *w) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAKE, 1, NULL, NULL, 0);
}

#endif
