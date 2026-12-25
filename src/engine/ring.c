#include "ring.h"

#include <stdlib.h>
#include <string.h>

int daw_ring_init(DAW_RING *ring, size_t item, size_t items) {
  size_t cap = 1;
  while (cap < items) {
    cap *= 2;
  }

  ring->slots = calloc(cap, item);
  ring->item = item;
  ring->cap = cap;
  atomic_init(&ring->head, 0);
  atomic_init(&ring->tail, 0);

  return ring->slots != NULL;
}

void daw_ring_fini(DAW_RING *ring) {
  free(ring->slots);
  ring->slots = NULL;
}

size_t daw_ring_space(DAW_RING *ring) {
  size_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
  size_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
  return ring->cap - (head - tail);
}

int daw_ring_push(DAW_RING *ring, const void *item) {
  size_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
  size_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);

  if (head - tail == ring->cap) {
    return 0;
  }

  memcpy(ring->slots + (head & (ring->cap - 1)) * ring->item, item, ring->item);
  atomic_store_explicit(&ring->head, head + 1, memory_order_release);
  return 1;
}

const void *daw_ring_peek(DAW_RING *ring) {
  size_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);
  size_t head = atomic_load_explicit(&ring->head, memory_order_acquire);

  if (head == tail) {
    return NULL;
  }

  return ring->slots + (tail & (ring->cap - 1)) * ring->item;
}

void daw_ring_pop(DAW_RING *ring) {
  size_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);
  atomic_store_explicit(&ring->tail, tail + 1, memory_order_release);
}
