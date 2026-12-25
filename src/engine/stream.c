#include "stream.h"

#include <stdlib.h>
#include <string.h>

DAW_STREAMS *daw_streams_new(void) {
  DAW_STREAMS *streams = calloc(1, sizeof(*streams));
  float *rings = streams
                     ? calloc((size_t)DAW_STREAM_SLOTS * DAW_STREAM_RING * 2,
                              sizeof(float))
                     : NULL;

  if (!rings) {
    free(streams);
    return NULL;
  }

  streams->rings = rings;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    streams->slot[i].ring = rings + (size_t)i * DAW_STREAM_RING * 2;
    atomic_init(&streams->slot[i].state, DAW_SLOT_FREE);
  }

  return streams;
}

void daw_streams_free(DAW_STREAMS *streams) {
  if (streams) {
    free(streams->rings);
    free(streams);
  }
}

static int claim(DAW_STREAMS *streams, const DAW_SAMPLE *sample, uint64_t start,
                 int back) {
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    DAW_STREAM_SLOT *slot = &streams->slot[i];
    /* taken first (the plan's threads claim at once: p2), filled, then
     * the reader's */
    uint32_t free_ = DAW_SLOT_FREE;

    if (!atomic_compare_exchange_strong_explicit(
            &slot->state, &free_, DAW_SLOT_TAKING, memory_order_acquire,
            memory_order_relaxed)) {
      continue;
    }

    slot->sample = sample;
    slot->start = start;
    slot->back = back;
    atomic_store_explicit(&slot->written, 0, memory_order_relaxed);
    atomic_store_explicit(&slot->read, 0, memory_order_relaxed);
    atomic_store_explicit(&slot->eof, 0, memory_order_relaxed);
    atomic_store_explicit(&slot->state, DAW_SLOT_CLAIMED, memory_order_release);

    return i;
  }

  atomic_fetch_add_explicit(&streams->refused, 1, memory_order_relaxed);
  return -1;
}

int daw_stream_claim(DAW_STREAMS *streams, const DAW_SAMPLE *sample,
                     uint64_t start) {
  return claim(streams, sample, start, 0);
}

int daw_stream_claim_back(DAW_STREAMS *streams, const DAW_SAMPLE *sample,
                          uint64_t start) {
  return claim(streams, sample, start, 1);
}

void daw_stream_release(DAW_STREAMS *streams, int slot) {
  if (slot >= 0) {
    atomic_store_explicit(&streams->slot[slot].state, DAW_SLOT_RELEASED,
                          memory_order_release);
  }
}

uint64_t daw_stream_length(DAW_STREAMS *streams, int slot) {
  DAW_STREAM_SLOT *ui_slot = &streams->slot[slot];
  if (!atomic_load_explicit(&ui_slot->eof, memory_order_acquire)) {
    return UINT64_MAX;
  }

  return ui_slot->start +
         atomic_load_explicit(&ui_slot->written, memory_order_relaxed);
}

uint32_t daw_stream_fetch(DAW_STREAMS *streams, int slot, uint64_t from,
                          uint32_t count, float *out) {
  DAW_STREAM_SLOT *ui_slot = &streams->slot[slot];
  const uint32_t ch = ui_slot->sample->channels;
  /* eof before written: written is final once eof is seen */
  const uint32_t eof =
      atomic_load_explicit(&ui_slot->eof, memory_order_acquire);
  const uint64_t written =
      atomic_load_explicit(&ui_slot->written, memory_order_acquire);
  const uint64_t read =
      atomic_load_explicit(&ui_slot->read, memory_order_relaxed);
  uint32_t got = 0;

  for (uint32_t k = 0; k < count; k++) {
    const uint64_t frame = from + k;
    float *dst = out + (size_t)k * ch;
    const uint64_t at = frame - ui_slot->start;

    if (frame < ui_slot->start || at >= written || at < read) {
      memset(dst, 0, ch * sizeof(float));
      if (frame >= ui_slot->start && at >= written && !eof) {
        atomic_fetch_add_explicit(&streams->underruns, 1, memory_order_relaxed);
      }

      continue;
    }

    memcpy(dst, ui_slot->ring + (at % DAW_STREAM_RING) * ch,
           ch * sizeof(float));
    got++;
  }

  /* what's behind the frame before from is the reader's again */
  const uint64_t keep =
      from > ui_slot->start + 1 ? from - 1 - ui_slot->start : 0;
  if (keep > read) {
    atomic_store_explicit(&ui_slot->read, keep < written ? keep : written,
                          memory_order_release);
  }

  return got;
}
