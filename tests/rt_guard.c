#include "rt_guard.h"

#include <pthread.h>
#include <stddef.h>

_Thread_local volatile int daw_rt_guarded;
atomic_int daw_rt_violations;
atomic_int daw_rt_guard_all;

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
void *__real_aligned_alloc(size_t align, size_t n);
int __real_posix_memalign(void **p, size_t align, size_t n);
int __real_pthread_mutex_lock(pthread_mutex_t *m);

void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t n, size_t size);
void *__wrap_realloc(void *p, size_t n);
void __wrap_free(void *p);
void *__wrap_aligned_alloc(size_t align, size_t n);
int __wrap_posix_memalign(void **p, size_t align, size_t n);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m);

static void check(void) {
  if (daw_rt_guarded ||
      atomic_load_explicit(&daw_rt_guard_all, memory_order_relaxed)) {
    atomic_fetch_add(&daw_rt_violations, 1);
  }
}

void *__wrap_malloc(size_t n) {
  check();
  return __real_malloc(n);
}

void *__wrap_calloc(size_t n, size_t size) {
  check();
  return __real_calloc(n, size);
}

void *__wrap_realloc(void *p, size_t n) {
  check();
  return __real_realloc(p, n);
}

void __wrap_free(void *p) {
  check();
  __real_free(p);
}

void *__wrap_aligned_alloc(size_t align, size_t n) {
  check();
  return __real_aligned_alloc(align, n);
}

int __wrap_posix_memalign(void **p, size_t align, size_t n) {
  check();
  return __real_posix_memalign(p, align, n);
}

int __wrap_pthread_mutex_lock(pthread_mutex_t *m) {
  check();
  return __real_pthread_mutex_lock(m);
}
