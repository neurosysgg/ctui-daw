#include "capture.h"
#include "device.h"

#include <stdlib.h>
#include <string.h>

DAW_CAPTURE *daw_capture_new(uint32_t n, int midi) {
  if (n > DAW_CAPTURE_LANES) {
    return NULL;
  }
  DAW_CAPTURE *c = calloc(1, sizeof(*c));
  if (!c) {
    return NULL;
  }
  c->n_lanes = n;
  if (midi &&
      (!(c->notes = malloc((size_t)DAW_CAPTURE_NOTES * sizeof(*c->notes))) ||
       !(c->ctls = malloc((size_t)DAW_CAPTURE_CTLS * sizeof(*c->ctls))) ||
       !(c->sx = malloc((size_t)DAW_CAPTURE_SX * sizeof(*c->sx))) ||
       !(c->sx_bytes = malloc(DAW_CAPTURE_SX_BYTES)))) {
    daw_capture_free(c); /* its rings not made yet: NULL */
    return NULL;
  }
  for (uint32_t k = 0; k < n; k++) {
    c->lane[k].slot[0] = c->lane[k].slot[1] = -1;
    c->lane[k].channels = 1;
    c->lane[k].ring = malloc((size_t)DAW_CAPTURE_RING * 2 * sizeof(float));
    if (!c->lane[k].ring) {
      daw_capture_free(c);
      return NULL;
    }
  }
  return c;
}

void daw_capture_free(DAW_CAPTURE *c) {
  if (c) {
    for (uint32_t k = 0; k < c->n_lanes; k++) {
      free(c->lane[k].ring);
    }
    free(c->notes);
    free(c->ctls);
    free(c->sx);
    free(c->sx_bytes);
    free(c);
  }
}

void daw_capture_write(DAW_CAPTURE *c, const float *const *in,
                       uint32_t frames) {
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    DAW_CAPTURE_LANE *l = &c->lane[k];
    const uint64_t w = atomic_load_explicit(&l->written, memory_order_relaxed);
    const uint64_t r = atomic_load_explicit(&l->read, memory_order_acquire);
    if (w - r + frames > DAW_CAPTURE_RING) {
      atomic_fetch_add_explicit(&l->lost, frames, memory_order_relaxed);
      continue;
    }
    const uint32_t ch = l->channels;
    for (uint32_t i = 0; i < ch; i++) {
      const int slot = l->slot[i] >= 0 ? l->slot[i] : l->slot[0];
      const float *src = slot >= 0 ? in[slot] : NULL;
      uint64_t at = w;
      for (uint32_t f = 0; f < frames; f++, at++) {
        l->ring[(at & (DAW_CAPTURE_RING - 1)) * ch + i] = src ? src[f] : 0.0f;
      }
    }
    atomic_store_explicit(&l->written, w + frames, memory_order_release);
  }
}

int daw_capture_midi_lane(const DAW_CAPTURE *c, uint32_t track) {
  for (uint32_t k = 0; track && k < c->n_midi && k < DAW_CAPTURE_MIDI; k++) {
    if (c->midi_track[k] == track) {
      return (int)k;
    }
  }
  return -1;
}

int daw_capture_note(DAW_CAPTURE *c, uint32_t lane, int64_t tick, int on,
                     uint8_t pitch, float velocity) {
  if (!c->notes) {
    return 0;
  }
  const uint32_t n = atomic_load_explicit(&c->n_notes, memory_order_relaxed);
  /* an on leaves room for the offs of every note that may be held */
  if (n >= DAW_CAPTURE_NOTES - (on ? 128u * DAW_CAPTURE_MIDI : 0u)) {
    atomic_fetch_add_explicit(&c->notes_lost, 1, memory_order_relaxed);
    return 0;
  }
  const uint32_t m = atomic_load_explicit(&c->n_marks, memory_order_relaxed);
  c->notes[n] = (DAW_CAPTURE_NOTE){tick,     (uint8_t)(on != 0),
                                   pitch,    (uint16_t)(m ? m - 1 : 0),
                                   velocity, (uint8_t)lane};
  atomic_store_explicit(&c->n_notes, n + 1, memory_order_release);
  return 1;
}

/* an entry whole, then published */
static int put_ctl(DAW_CAPTURE *c, uint32_t lane, int64_t tick, uint8_t kind,
                   uint16_t number, float value, uint8_t pitch) {
  if (!c->ctls) {
    return 0;
  }
  const uint32_t n = atomic_load_explicit(&c->n_ctls, memory_order_relaxed);
  if (n >= DAW_CAPTURE_CTLS) {
    atomic_fetch_add_explicit(&c->ctls_lost, 1, memory_order_relaxed);
    return 0;
  }
  const uint32_t m = atomic_load_explicit(&c->n_marks, memory_order_relaxed);
  c->ctls[n] =
      (DAW_CAPTURE_CTL){tick,  kind,          number, (uint16_t)(m ? m - 1 : 0),
                        value, (uint8_t)lane, pitch};
  atomic_store_explicit(&c->n_ctls, n + 1, memory_order_release);
  return 1;
}

int daw_capture_ctl(DAW_CAPTURE *c, uint32_t lane, int64_t tick, uint8_t kind,
                    uint16_t number, float value) {
  return put_ctl(c, lane, tick, kind, number, value, 0);
}

int daw_capture_expr(DAW_CAPTURE *c, uint32_t lane, int64_t tick, uint8_t pitch,
                     uint8_t dim, float value) {
  return put_ctl(c, lane, tick, DAW_EV_EXPR, dim, value, pitch & 0x7f);
}

int daw_capture_sysex(DAW_CAPTURE *c, uint32_t lane, int64_t tick,
                      const uint8_t *data, uint32_t len) {
  if (!c->sx || !c->sx_bytes) {
    return 0;
  }
  const uint32_t n = atomic_load_explicit(&c->n_sx, memory_order_relaxed);
  if (n >= DAW_CAPTURE_SX || len > DAW_CAPTURE_SX_BYTES - c->sx_used) {
    atomic_fetch_add_explicit(&c->sx_lost, 1, memory_order_relaxed);
    return 0;
  }
  memcpy(c->sx_bytes + c->sx_used, data, len);
  const uint32_t m = atomic_load_explicit(&c->n_marks, memory_order_relaxed);
  c->sx[n] = (DAW_CAPTURE_SYSEX){tick, c->sx_used, len,
                                 (uint16_t)(m ? m - 1 : 0), (uint8_t)lane};
  c->sx_used += len;
  atomic_store_explicit(&c->n_sx, n + 1, memory_order_release);
  return 1;
}

size_t daw_capture_read(DAW_CAPTURE *c, uint32_t k, float *out, size_t max) {
  DAW_CAPTURE_LANE *l = &c->lane[k];
  const uint64_t w = atomic_load_explicit(&l->written, memory_order_acquire);
  const uint64_t r = atomic_load_explicit(&l->read, memory_order_relaxed);
  size_t n = (size_t)(w - r) < max ? (size_t)(w - r) : max;
  const uint32_t ch = l->channels;
  size_t done = 0;
  while (done < n) {
    const size_t at = (size_t)((r + done) & (DAW_CAPTURE_RING - 1));
    size_t run = DAW_CAPTURE_RING - at;
    run = run < n - done ? run : n - done;
    memcpy(out + done * ch, l->ring + at * ch, run * ch * sizeof(float));
    done += run;
  }
  atomic_store_explicit(&l->read, r + n, memory_order_release);
  return n;
}

size_t daw_capture_segments(const DAW_CAPTURE *c, uint32_t k, int64_t frames,
                            DAW_CAPTURE_SEGMENT *out, size_t max) {
  const DAW_CAPTURE_LANE *l = &c->lane[k];
  const uint32_t n = atomic_load_explicit(&c->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&c->played, memory_order_acquire);
  size_t got = 0;
  for (uint32_t m = 0; m < n && got < max; m++) {
    const int64_t a = (int64_t)c->mark[m].file;
    const int64_t b = m + 1 < n ? (int64_t)c->mark[m + 1].file : played;
    DAW_CAPTURE_SEGMENT s = {c->mark[m].pos, a + l->latency, b - a};
    if (s.offset < 0) { /* a negative offset: the take's first frames */
      s.pos -= s.offset;
      s.length += s.offset;
      s.offset = 0;
    }
    if (s.offset + s.length > frames) {
      s.length = frames - s.offset; /* the tail cut short */
    }
    if (s.length > 0) {
      out[got++] = s;
    }
  }
  return got;
}

size_t daw_capture_spans(const DAW_CAPTURE *c, DAW_CAPTURE_SEGMENT *out,
                         size_t max) {
  const uint32_t n = atomic_load_explicit(&c->n_marks, memory_order_acquire);
  const int64_t played =
      (int64_t)atomic_load_explicit(&c->played, memory_order_acquire);
  size_t got = 0;
  for (uint32_t m = 0; m < n && got < max; m++) {
    const int64_t a = (int64_t)c->mark[m].file;
    const int64_t b = m + 1 < n ? (int64_t)c->mark[m + 1].file : played;
    if (b > a) {
      out[got++] = (DAW_CAPTURE_SEGMENT){c->mark[m].pos, 0, b - a};
    }
  }
  return got;
}
