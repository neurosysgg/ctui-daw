#include "stream.h"

#include <stdlib.h>
#include <string.h>

DAW_STREAMS *daw_streams_new(void) {
  DAW_STREAMS *s = calloc(1, sizeof(*s));
  float *rings =
      s ? calloc((size_t)DAW_STREAM_SLOTS * DAW_STREAM_RING * 2, sizeof(float))
        : NULL;
  if (!rings) {
    free(s);
    return NULL;
  }
  s->rings = rings;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    s->slot[i].ring = rings + (size_t)i * DAW_STREAM_RING * 2;
    atomic_init(&s->slot[i].state, DAW_SLOT_FREE);
  }
  return s;
}

void daw_streams_free(DAW_STREAMS *s) {
  if (s) {
    free(s->rings);
    free(s);
  }
}

static int claim(DAW_STREAMS *s, const DAW_SAMPLE *smp, uint64_t start,
                 int back) {
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    DAW_STREAM_SLOT *sl = &s->slot[i];
    /* taken first (the plan's threads claim at once: p2), filled, then
     * the reader's */
    uint32_t free_ = DAW_SLOT_FREE;
    if (!atomic_compare_exchange_strong_explicit(
            &sl->state, &free_, DAW_SLOT_TAKING, memory_order_acquire,
            memory_order_relaxed)) {
      continue;
    }
    sl->sample = smp;
    sl->start = start;
    sl->back = back;
    atomic_store_explicit(&sl->written, 0, memory_order_relaxed);
    atomic_store_explicit(&sl->read, 0, memory_order_relaxed);
    atomic_store_explicit(&sl->eof, 0, memory_order_relaxed);
    atomic_store_explicit(&sl->state, DAW_SLOT_CLAIMED, memory_order_release);
    return i;
  }
  atomic_fetch_add_explicit(&s->refused, 1, memory_order_relaxed);
  return -1;
}

int daw_stream_claim(DAW_STREAMS *s, const DAW_SAMPLE *smp, uint64_t start) {
  return claim(s, smp, start, 0);
}

int daw_stream_claim_back(DAW_STREAMS *s, const DAW_SAMPLE *smp,
                          uint64_t start) {
  return claim(s, smp, start, 1);
}

void daw_stream_release(DAW_STREAMS *s, int slot) {
  if (slot >= 0) {
    atomic_store_explicit(&s->slot[slot].state, DAW_SLOT_RELEASED,
                          memory_order_release);
  }
}

uint64_t daw_stream_length(DAW_STREAMS *s, int slot) {
  DAW_STREAM_SLOT *sl = &s->slot[slot];
  if (!atomic_load_explicit(&sl->eof, memory_order_acquire)) {
    return UINT64_MAX;
  }
  return sl->start + atomic_load_explicit(&sl->written, memory_order_relaxed);
}

uint32_t daw_stream_fetch(DAW_STREAMS *s, int slot, uint64_t from, uint32_t n,
                          float *out) {
  DAW_STREAM_SLOT *sl = &s->slot[slot];
  const uint32_t ch = sl->sample->channels;
  /* eof before written: written is final once eof is seen */
  const uint32_t eof = atomic_load_explicit(&sl->eof, memory_order_acquire);
  const uint64_t written =
      atomic_load_explicit(&sl->written, memory_order_acquire);
  const uint64_t read = atomic_load_explicit(&sl->read, memory_order_relaxed);
  uint32_t got = 0;
  for (uint32_t k = 0; k < n; k++) {
    const uint64_t f = from + k;
    float *dst = out + (size_t)k * ch;
    const uint64_t at = f - sl->start;
    if (f < sl->start || at >= written || at < read) {
      memset(dst, 0, ch * sizeof(float));
      if (f >= sl->start && at >= written && !eof) {
        atomic_fetch_add_explicit(&s->underruns, 1, memory_order_relaxed);
      }
      continue;
    }
    memcpy(dst, sl->ring + (at % DAW_STREAM_RING) * ch, ch * sizeof(float));
    got++;
  }
  /* what's behind the frame before from is the reader's again */
  const uint64_t keep = from > sl->start + 1 ? from - 1 - sl->start : 0;
  if (keep > read) {
    atomic_store_explicit(&sl->read, keep < written ? keep : written,
                          memory_order_release);
  }
  return got;
}
