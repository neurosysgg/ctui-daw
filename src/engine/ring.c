#include "ring.h"

#include <stdlib.h>
#include <string.h>

int daw_ring_init(DAW_RING *r, size_t item, size_t items) {
  size_t cap = 1;
  while (cap < items) {
    cap *= 2;
  }
  r->slots = calloc(cap, item);
  r->item = item;
  r->cap = cap;
  atomic_init(&r->head, 0);
  atomic_init(&r->tail, 0);
  return r->slots != NULL;
}

void daw_ring_fini(DAW_RING *r) {
  free(r->slots);
  r->slots = NULL;
}

size_t daw_ring_space(DAW_RING *r) {
  size_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
  size_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
  return r->cap - (head - tail);
}

int daw_ring_push(DAW_RING *r, const void *item) {
  size_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
  size_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
  if (head - tail == r->cap) {
    return 0;
  }
  memcpy(r->slots + (head & (r->cap - 1)) * r->item, item, r->item);
  atomic_store_explicit(&r->head, head + 1, memory_order_release);
  return 1;
}

const void *daw_ring_peek(DAW_RING *r) {
  size_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
  size_t head = atomic_load_explicit(&r->head, memory_order_acquire);
  if (head == tail) {
    return NULL;
  }
  return r->slots + (tail & (r->cap - 1)) * r->item;
}

void daw_ring_pop(DAW_RING *r) {
  size_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
  atomic_store_explicit(&r->tail, tail + 1, memory_order_release);
}
