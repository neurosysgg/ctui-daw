#include "capture.h"
#include "device.h"

#include <stdlib.h>
#include <string.h>

DAW_CAPTURE *daw_capture_new(uint32_t count, int midi) {
  if (count > DAW_CAPTURE_LANES) {
    return NULL;
  }

  DAW_CAPTURE *capture = calloc(1, sizeof(*capture));
  if (!capture) {
    return NULL;
  }

  capture->n_lanes = count;
  if (midi &&
      (!(capture->notes =
             malloc((size_t)DAW_CAPTURE_NOTES * sizeof(*capture->notes))) ||
       !(capture->ctls =
             malloc((size_t)DAW_CAPTURE_CTLS * sizeof(*capture->ctls))) ||
       !(capture->sx = malloc((size_t)DAW_CAPTURE_SX * sizeof(*capture->sx))) ||
       !(capture->sx_bytes = malloc(DAW_CAPTURE_SX_BYTES)))) {
    daw_capture_free(capture); /* its rings not made yet: NULL */
    return NULL;
  }

  for (uint32_t k = 0; k < count; k++) {
    capture->lane[k].slot[0] = capture->lane[k].slot[1] = -1;
    capture->lane[k].channels = 1;
    capture->lane[k].ring =
        malloc((size_t)DAW_CAPTURE_RING * 2 * sizeof(float));

    if (!capture->lane[k].ring) {
      daw_capture_free(capture);
      return NULL;
    }
  }

  return capture;
}

void daw_capture_free(DAW_CAPTURE *capture) {
  if (capture) {
    for (uint32_t k = 0; k < capture->n_lanes; k++) {
      free(capture->lane[k].ring);
    }

    free(capture->notes);
    free(capture->ctls);
    free(capture->sx);
    free(capture->sx_bytes);
    free(capture);
  }
}

void daw_capture_write(DAW_CAPTURE *capture, const float *const *in,
                       uint32_t frames) {
  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    DAW_CAPTURE_LANE *lane = &capture->lane[k];
    const uint64_t w =
        atomic_load_explicit(&lane->written, memory_order_relaxed);
    const uint64_t read_at =
        atomic_load_explicit(&lane->read, memory_order_acquire);

    if (w - read_at + frames > DAW_CAPTURE_RING) {
      atomic_fetch_add_explicit(&lane->lost, frames, memory_order_relaxed);
      continue;
    }

    const uint32_t ch = lane->channels;
    for (uint32_t i = 0; i < ch; i++) {
      const int slot = lane->slot[i] >= 0 ? lane->slot[i] : lane->slot[0];
      const float *src = slot >= 0 ? in[slot] : NULL;
      uint64_t at = w;

      for (uint32_t frame = 0; frame < frames; frame++, at++) {
        lane->ring[(at & (DAW_CAPTURE_RING - 1)) * ch + i] =
            src ? src[frame] : 0.0f;
      }
    }

    atomic_store_explicit(&lane->written, w + frames, memory_order_release);
  }
}

int daw_capture_midi_lane(const DAW_CAPTURE *capture, uint32_t track) {
  for (uint32_t k = 0; track && k < capture->n_midi && k < DAW_CAPTURE_MIDI;
       k++) {
    if (capture->midi_track[k] == track) {
      return (int)k;
    }
  }

  return -1;
}

int daw_capture_note(DAW_CAPTURE *capture, uint32_t lane, int64_t tick, int on,
                     uint8_t pitch, float velocity) {
  if (!capture->notes) {
    return 0;
  }

  const uint32_t count =
      atomic_load_explicit(&capture->n_notes, memory_order_relaxed);
  /* an on leaves room for the offs of every note that may be held */
  if (count >= DAW_CAPTURE_NOTES - (on ? 128u * DAW_CAPTURE_MIDI : 0u)) {
    atomic_fetch_add_explicit(&capture->notes_lost, 1, memory_order_relaxed);
    return 0;
  }

  const uint32_t total =
      atomic_load_explicit(&capture->n_marks, memory_order_relaxed);
  capture->notes[count] = (DAW_CAPTURE_NOTE){
      tick,     (uint8_t)(on != 0), pitch, (uint16_t)(total ? total - 1 : 0),
      velocity, (uint8_t)lane};
  atomic_store_explicit(&capture->n_notes, count + 1, memory_order_release);

  return 1;
}

/* an entry whole, then published */
static int put_ctl(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                   uint8_t kind, uint16_t number, float value, uint8_t pitch) {
  if (!capture->ctls) {
    return 0;
  }

  const uint32_t count =
      atomic_load_explicit(&capture->n_ctls, memory_order_relaxed);
  if (count >= DAW_CAPTURE_CTLS) {
    atomic_fetch_add_explicit(&capture->ctls_lost, 1, memory_order_relaxed);
    return 0;
  }

  const uint32_t total =
      atomic_load_explicit(&capture->n_marks, memory_order_relaxed);
  capture->ctls[count] = (DAW_CAPTURE_CTL){
      tick,  kind,          number, (uint16_t)(total ? total - 1 : 0),
      value, (uint8_t)lane, pitch};
  atomic_store_explicit(&capture->n_ctls, count + 1, memory_order_release);

  return 1;
}

int daw_capture_ctl(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                    uint8_t kind, uint16_t number, float value) {
  return put_ctl(capture, lane, tick, kind, number, value, 0);
}

int daw_capture_expr(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                     uint8_t pitch, uint8_t dim, float value) {
  return put_ctl(capture, lane, tick, DAW_EV_EXPR, dim, value, pitch & 0x7f);
}

int daw_capture_sysex(DAW_CAPTURE *capture, uint32_t lane, int64_t tick,
                      const uint8_t *data, uint32_t len) {
  if (!capture->sx || !capture->sx_bytes) {
    return 0;
  }

  const uint32_t count =
      atomic_load_explicit(&capture->n_sx, memory_order_relaxed);
  if (count >= DAW_CAPTURE_SX ||
      len > DAW_CAPTURE_SX_BYTES - capture->sx_used) {
    atomic_fetch_add_explicit(&capture->sx_lost, 1, memory_order_relaxed);
    return 0;
  }

  memcpy(capture->sx_bytes + capture->sx_used, data, len);
  const uint32_t total =
      atomic_load_explicit(&capture->n_marks, memory_order_relaxed);

  capture->sx[count] =
      (DAW_CAPTURE_SYSEX){tick, capture->sx_used, len,
                          (uint16_t)(total ? total - 1 : 0), (uint8_t)lane};
  capture->sx_used += len;
  atomic_store_explicit(&capture->n_sx, count + 1, memory_order_release);

  return 1;
}

size_t daw_capture_read(DAW_CAPTURE *capture, uint32_t idx, float *out,
                        size_t max) {
  DAW_CAPTURE_LANE *lane = &capture->lane[idx];
  const uint64_t w = atomic_load_explicit(&lane->written, memory_order_acquire);
  const uint64_t read_at =
      atomic_load_explicit(&lane->read, memory_order_relaxed);
  size_t part = (size_t)(w - read_at) < max ? (size_t)(w - read_at) : max;
  const uint32_t ch = lane->channels;
  size_t done = 0;

  while (done < part) {
    const size_t at = (size_t)((read_at + done) & (DAW_CAPTURE_RING - 1));
    size_t run = DAW_CAPTURE_RING - at;

    run = run < part - done ? run : part - done;
    memcpy(out + done * ch, lane->ring + at * ch, run * ch * sizeof(float));
    done += run;
  }

  atomic_store_explicit(&lane->read, read_at + part, memory_order_release);
  return part;
}

size_t daw_capture_segments(const DAW_CAPTURE *capture, uint32_t idx,
                            int64_t frames, DAW_CAPTURE_SEGMENT *out,
                            size_t max) {
  const DAW_CAPTURE_LANE *lane = &capture->lane[idx];
  const uint32_t count =
      atomic_load_explicit(&capture->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&capture->played, memory_order_acquire);
  size_t got = 0;

  for (uint32_t total = 0; total < count && got < max; total++) {
    const int64_t a = (int64_t)capture->mark[total].file;
    const int64_t b =
        total + 1 < count ? (int64_t)capture->mark[total + 1].file : played;
    DAW_CAPTURE_SEGMENT seg = {capture->mark[total].pos, a + lane->latency,
                               b - a};

    if (seg.offset < 0) {
      /* a negative offset: the take's first frames */
      seg.pos -= seg.offset;
      seg.length += seg.offset;
      seg.offset = 0;
    }

    if (seg.offset + seg.length > frames) {
      seg.length = frames - seg.offset; /* the tail cut short */
    }

    if (seg.length > 0) {
      out[got++] = seg;
    }
  }

  return got;
}

size_t daw_capture_spans(const DAW_CAPTURE *capture, DAW_CAPTURE_SEGMENT *out,
                         size_t max) {
  const uint32_t count =
      atomic_load_explicit(&capture->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&capture->played, memory_order_acquire);
  size_t got = 0;

  for (uint32_t total = 0; total < count && got < max; total++) {
    const int64_t a = (int64_t)capture->mark[total].file;
    const int64_t b =
        total + 1 < count ? (int64_t)capture->mark[total + 1].file : played;

    if (b > a) {
      out[got++] = (DAW_CAPTURE_SEGMENT){capture->mark[total].pos, 0, b - a};
    }
  }

  return got;
}
