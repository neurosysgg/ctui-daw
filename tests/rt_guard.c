#include "rt_guard.h"

#include <pthread.h>
#include <stddef.h>

_Thread_local volatile int daw_rt_guarded;
atomic_int daw_rt_violations;
atomic_int daw_rt_guard_all;
_Thread_local volatile long daw_rt_fail_in;

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
#ifdef _WIN32
/* UCRT's aligned memory (os_win.c's daw_os_aligned_alloc) */
void *__real__aligned_malloc(size_t n, size_t align);
void __real__aligned_free(void *p);
#else
void *__real_aligned_alloc(size_t align, size_t n);
int __real_posix_memalign(void **p, size_t align, size_t n);
#endif
int __real_pthread_mutex_lock(pthread_mutex_t *m);

void *__wrap_malloc(size_t count);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *ptr, size_t len);
void __wrap_free(void *ptr);
#ifdef _WIN32
void *__wrap__aligned_malloc(size_t n, size_t align);
void __wrap__aligned_free(void *p);
#else
void *__wrap_aligned_alloc(size_t align, size_t count);
int __wrap_posix_memalign(void **ptr, size_t align, size_t count);
#endif
int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex);

static void check(void) {
  if (daw_rt_guarded ||
      atomic_load_explicit(&daw_rt_guard_all, memory_order_relaxed)) {
    atomic_fetch_add(&daw_rt_violations, 1);
  }
}

static int refused(void) {
  if (daw_rt_fail_in > 0) {
    daw_rt_fail_in = daw_rt_fail_in - 1;
    return daw_rt_fail_in == 0;
  }

  return 0;
}

void *__wrap_malloc(size_t count) {
  check();
  if (refused()) {
    return NULL;
  }

  return __real_malloc(count);
}

void *__wrap_calloc(size_t count, size_t size) {
  check();
  if (refused()) {
    return NULL;
  }

  return __real_calloc(count, size);
}

void *__wrap_realloc(void *ptr, size_t len) {
  check();
  if (refused()) {
    return NULL;
  }

  return __real_realloc(ptr, len);
}

void __wrap_free(void *ptr) {
  check();
  __real_free(ptr);
}

#ifdef _WIN32
void *__wrap__aligned_malloc(size_t n, size_t align) {
  check();
  if (refused()) {
    return NULL;
  }

  return __real__aligned_malloc(n, align);
}

void __wrap__aligned_free(void *p) {
  check();
  __real__aligned_free(p);
}
#else
void *__wrap_aligned_alloc(size_t align, size_t count) {
  check();
  if (refused()) {
    return NULL;
  }

  return __real_aligned_alloc(align, count);
}

int __wrap_posix_memalign(void **ptr, size_t align, size_t count) {
  check();
  return __real_posix_memalign(ptr, align, count);
}
#endif

int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex) {
  check();
  return __real_pthread_mutex_lock(mutex);
}
