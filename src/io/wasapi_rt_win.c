/* The WASAPI driver's realtime thread (wasapi_win.c says how the two work
 * together): the output's events, the inputs read, a cycle run. */
#include "wasapi_internal.h"

#include <string.h>

#include "os/thread.h"

/* --- the realtime thread: inputs ----------------------------------------- */

static void in_drain(STREAM *c, HANDLE poke) {
  UINT32 n = 0;
  HRESULT hr;
  while (
      SUCCEEDED(hr = IAudioCaptureClient_GetNextPacketSize(c->capture, &n)) &&
      n) {
    BYTE *p;
    UINT32 got = 0;
    DWORD flags = 0;
    hr =
        IAudioCaptureClient_GetBuffer(c->capture, &p, &got, &flags, NULL, NULL);
    if (hr != S_OK) {
      break;
    }
    const float *f = (const float *)(void *)p;
    for (UINT32 i = 0; i < got; i++) {
      float *to = &c->ring[(size_t)((c->w + i) & (IN_RING - 1)) * c->channels];
      if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
        memset(to, 0, c->channels * sizeof *to);
      } else {
        memcpy(to, f + (size_t)i * c->channels, c->channels * sizeof *to);
      }
    }
    c->w += got;
    IAudioCaptureClient_ReleaseBuffer(c->capture, got);
  }
  if (FAILED(hr)) {
    atomic_store(&c->lost, 1);
    SetEvent(poke);
  }
}

/* whether c has n frames at c->r for this cycle: a packet's worth stays
 * behind them, so the next one coming late is no gap */
static int in_ready(WASAPI *w, STREAM *c, uint32_t n) {
  if (atomic_load(&c->lost)) {
    return 0;
  }
  in_drain(c, w->poke);
  const uint64_t fill = c->w - c->r, need = (uint64_t)n + c->period;
  if (!c->primed) {
    if (fill < need) {
      return 0;
    }
    c->primed = 1;
    c->r = c->w - need;
  } else if (fill < n) { /* run dry: filled up again first */
    c->primed = 0;
    w->cycle.xruns++;
    return 0;
  } else if (fill > need + 2 * (uint64_t)(n > c->period ? n : c->period)) {
    c->r = c->w - need; /* its clock's ahead, or we were held up */
  }
  return 1;
}

static void inputs(WASAPI *w, const SET *s, uint32_t n) {
  int ready[DAW_DRIVER_INPUTS] = {0};
  for (int i = 0; s && i < s->n_in; i++) {
    ready[i] = in_ready(w, s->in[i], n);
  }
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    const int i = s ? s->slot[k].in : -1;
    w->cycle.in[k] = NULL;
    if (i < 0 || !ready[i]) {
      continue;
    }
    const STREAM *c = s->in[i];
    const uint32_t ch = s->slot[k].channel;
    for (uint32_t j = 0; j < n; j++) {
      w->in_buf[k][j] =
          c->ring[(size_t)((c->r + j) & (IN_RING - 1)) * c->channels + ch];
    }
    w->cycle.in[k] = w->in_buf[k];
  }
  for (int i = 0; s && i < s->n_in; i++) {
    s->in[i]->r += ready[i] ? n : 0;
  }
}

/* --- the realtime thread: a cycle ---------------------------------------- */

static void cycle(WASAPI *w, const SET *s, uint32_t n) {
  const uint32_t rate = w->cfg.rate;
  const int64_t t0 = daw_win_now();
  const int64_t len = (int64_t)n * 1000000000 / rate;
  /* the time the cycle stands for: a cycle on from the last, drawn slowly
   * to the wakes', or started over when they're apart */
  w->ref += len;
  const int64_t off = t0 - w->ref;
  if (off > len || off < -len) {
    w->ref = t0;
  } else {
    w->ref += off / 16;
  }
  inputs(w, s, n);
  w->cycle.midi = w->midi_buf;
  w->cycle.n_midi =
      daw_win_midi_take(w->midi, w->midi_buf, DAW_DRIVER_MIDI, w->sx_buf,
                        sizeof w->sx_buf, w->ref, n, rate);
  w->n_mout = 0;
  w->cycle.midi_out = w->mout;
  w->cycle.midi_out_cap = DAW_DRIVER_MIDI;
  w->cycle.n_midi_out = &w->n_mout;
  w->cfg.process(w->cfg.user, w->buf, n, &w->cycle);
  /* a cycle on, so the time process takes isn't in it (DAW_DRIVER_INFO's
   * midi_out_latency) */
  daw_win_midi_send(w->midi, w->mout, w->n_mout, w->ref + len, rate);
  w->cycle.load = (float)((double)(daw_win_now() - t0) / (double)len);
  uint32_t bits;
  memcpy(&bits, &w->cycle.load, sizeof bits);
  atomic_store_explicit(&w->load_bits, bits, memory_order_relaxed);
  atomic_store_explicit(&w->quantum, n, memory_order_relaxed);
  atomic_store_explicit(&w->xruns, w->cycle.xruns, memory_order_relaxed);
  atomic_fetch_add_explicit(&w->cycles, 1, memory_order_relaxed);
}

/* --- the realtime thread: the output ------------------------------------- */

static int32_t to_int(float v, double top) {
  const double x = (double)v * top;
  return (int32_t)(x >= top - 1 ? top - 1 : x <= -top ? -top : x);
}

static void put(BYTE *p, SAMPLE f, float v) {
  int32_t i;
  int16_t h;
  switch (f) {
  case S_F32:
    memcpy(p, &v, 4);
    break;
  case S_I32:
    i = to_int(v, 2147483648.0);
    memcpy(p, &i, 4);
    break;
  case S_I24:
    i = to_int(v, 8388608.0);
    p[0] = (BYTE)i;
    p[1] = (BYTE)(i >> 8);
    p[2] = (BYTE)(i >> 16);
    break;
  case S_I16:
    h = (int16_t)to_int(v, 32768.0);
    memcpy(p, &h, 2);
    break;
  }
}

uint32_t daw_wasapi_sample_bytes(SAMPLE f) {
  return f == S_I16 ? 2 : f == S_I24 ? 3 : 4;
}

/* left and right into the first two channels, the rest silent; a mono one
 * their mean */
static void write_out(const STREAM *o, BYTE *p, const float *buf, uint32_t n) {
  const uint32_t b = daw_wasapi_sample_bytes(o->sample);
  memset(p, 0, (size_t)n * o->channels * b);
  for (uint32_t i = 0; i < n; i++, p += (size_t)b * o->channels) {
    if (o->channels == 1) {
      put(p, o->sample, 0.5f * (buf[2 * i] + buf[2 * i + 1]));
    } else {
      put(p, o->sample, buf[2 * i]);
      put(p + b, o->sample, buf[2 * i + 1]);
    }
  }
}

static int out_silence(STREAM *o, uint32_t n) {
  BYTE *p;
  return SUCCEEDED(IAudioRenderClient_GetBuffer(o->render, n, &p)) &&
         SUCCEEDED(IAudioRenderClient_ReleaseBuffer(
             o->render, n, AUDCLNT_BUFFERFLAGS_SILENT));
}

/* the output's event: as many cycles as there's room for. 0: it's gone */
static int out_wake(WASAPI *w, const SET *s) {
  STREAM *o = s->out;
  uint32_t room = o->chunk;
  const int64_t now = daw_win_now();
  if (o->exclusive) {
    /* two buffers taking turns: this one's ours whole; two periods since
     * the last wake, and one was played again */
    if (o->woke &&
        now - o->woke > (int64_t)o->chunk * 2000000000 / w->cfg.rate) {
      w->cycle.xruns++;
    }
  } else {
    UINT32 pad = 0;
    if (FAILED(IAudioClient_GetCurrentPadding(o->client, &pad))) {
      return 0;
    }
    if (o->woke && pad == 0) {
      w->cycle.xruns++;
    }
    /* kept at a cycle and a period, whatever the endpoint's buffer */
    const uint32_t full = o->chunk + o->period;
    room = full > pad ? full - pad : 0;
  }
  o->woke = now;
  for (; room >= o->chunk; room -= o->chunk) {
    cycle(w, s, o->chunk);
    BYTE *p;
    if (FAILED(IAudioRenderClient_GetBuffer(o->render, o->chunk, &p))) {
      return 0;
    }
    write_out(o, p, w->buf, o->chunk);
    if (FAILED(IAudioRenderClient_ReleaseBuffer(o->render, o->chunk, 0))) {
      return 0;
    }
  }
  return 1;
}

void *daw_wasapi_run(void *v) {
  WASAPI *w = v;
  const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  daw_driver_rt_thread();
  SET *s = NULL;
  int64_t due = daw_win_now();
  const uint32_t idle =
      w->cfg.quantum < MAX_FRAMES ? w->cfg.quantum : MAX_FRAMES;
  while (!atomic_load(&w->stop_rt)) {
    SET *nx = atomic_exchange(&w->next, NULL);
    if (nx) {
      s = nx;
      SetEvent(w->ack);
    }
    STREAM *o = s ? s->out : NULL;
    if (!o || atomic_load(&o->lost)) { /* by the clock */
      const int64_t now = daw_win_now();
      if (now - due > 100000000 || due - now > 1000000000) {
        due = now;
      }
      cycle(w, s, idle);
      due += (int64_t)idle * 1000000000 / w->cfg.rate;
      daw_os_sleep_until(due);
      continue;
    }
    int ok = 1;
    if (!o->started) {
      ok = out_silence(o, o->exclusive ? o->buffer : o->period) &&
           SUCCEEDED(IAudioClient_Start(o->client));
      o->started = ok;
    }
    if (ok) {
      const HANDLE h[2] = {w->wake, o->event};
      const DWORD r = WaitForMultipleObjects(2, h, FALSE, 1000);
      if (r == WAIT_OBJECT_0) {
        continue;
      }
      ok = r == WAIT_OBJECT_0 + 1 && out_wake(w, s);
    }
    if (!ok) {
      atomic_store(&o->lost, 1);
      due = daw_win_now();
      SetEvent(w->poke);
    }
  }
  if (SUCCEEDED(com)) {
    CoUninitialize();
  }
  return NULL;
}
