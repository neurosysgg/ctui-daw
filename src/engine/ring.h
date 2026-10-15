#ifndef DAW_RING_H
#define DAW_RING_H

#include <stdatomic.h>
#include <stddef.h>

/* A single-producer, single-consumer queue of fixed-size items: the UI
 * thread's commands to the realtime thread, and what the realtime
 * thread hands back to be freed. Neither side blocks or allocates (the
 * storage is allocated by daw_ring_init, on the UI side); a full ring
 * refuses the push. head is the producer's, tail the consumer's: the
 * producer writes a slot and then publishes head (release), the consumer
 * reads head (acquire) before the slot, and the same the other way for
 * a slot coming free. ctui-mus's router/ring_buffer.h is the lossy
 * float version of the same shape. */

typedef struct {
  unsigned char *slots;
  size_t item, cap;   /* cap a power of two */
  atomic_size_t head; /* items ever pushed */
  atomic_size_t tail; /* items ever popped */
} DAW_RING;

/* room for at least `items` items of `item` bytes; 0 out of memory */
int daw_ring_init(DAW_RING *r, size_t item, size_t items);
void daw_ring_fini(DAW_RING *r);

/* the producer's: 0 when full */
int daw_ring_push(DAW_RING *r, const void *item);
size_t daw_ring_space(DAW_RING *r);

/* the consumer's: the oldest item (NULL when empty), valid until popped */
const void *daw_ring_peek(DAW_RING *r);
void daw_ring_pop(DAW_RING *r);

#endif
