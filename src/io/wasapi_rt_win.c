/* The WASAPI driver's realtime thread (wasapi_win.c says how the two work
 * together): the output's events, the inputs read, a cycle run. */
#include "wasapi_internal.h"

#include <string.h>

#include "os/thread.h"

/* --- the realtime thread: inputs ----------------------------------------- */

static void in_drain(STREAM *stream, HANDLE poke) {
  UINT32 count = 0;
  HRESULT hr;

  while (SUCCEEDED(hr = IAudioCaptureClient_GetNextPacketSize(stream->capture,
                                                              &count)) &&
         count) {
    BYTE *byte;
    UINT32 got = 0;
    DWORD flags = 0;

    hr = IAudioCaptureClient_GetBuffer(stream->capture, &byte, &got, &flags,
                                       NULL, NULL);
    if (hr != S_OK) {
      break;
    }

    const float *frame = (const float *)(void *)byte;
    for (UINT32 i = 0; i < got; i++) {
      float *to = &stream->ring[(size_t)((stream->w + i) & (IN_RING - 1)) *
                                stream->channels];
      if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
        memset(to, 0, stream->channels * sizeof *to);
      }

      else {
        memcpy(to, frame + (size_t)i * stream->channels,
               stream->channels * sizeof *to);
      }
    }

    stream->w += got;
    IAudioCaptureClient_ReleaseBuffer(stream->capture, got);
  }

  if (FAILED(hr)) {
    atomic_store(&stream->lost, 1);
    SetEvent(poke);
  }
}

/* whether `stream` has `count` frames at stream->r for this cycle: a packet's
 * worth stays behind them, so the next one coming late is no gap */
static int in_ready(WASAPI *w, STREAM *stream, uint32_t count) {
  if (atomic_load(&stream->lost)) {
    return 0;
  }

  in_drain(stream, w->poke);
  const uint64_t fill = stream->w - stream->r;
  const uint64_t need = (uint64_t)count + stream->period;

  if (!stream->primed) {
    if (fill < need) {
      return 0;
    }

    stream->primed = 1;
    stream->r = stream->w - need;
  }

  else if (fill < count) {
    /* run dry: filled up again first */
    stream->primed = 0;
    w->cycle.xruns++;
    return 0;
  }

  else if (fill > need + 2 * (uint64_t)(count > stream->period
                                            ? count
                                            : stream->period)) {
    stream->r = stream->w - need; /* its clock's ahead, or we were held up */
  }

  return 1;
}

static void inputs(WASAPI *w, const SET *set, uint32_t count) {
  int ready[DAW_DRIVER_INPUTS] = {0};
  for (int i = 0; set && i < set->n_in; i++) {
    ready[i] = in_ready(w, set->in[i], count);
  }

  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    const int i = set ? set->slot[k].in : -1;
    w->cycle.in[k] = NULL;

    if (i < 0 || !ready[i]) {
      continue;
    }

    const STREAM *stream = set->in[i];
    const uint32_t ch = set->slot[k].channel;

    for (uint32_t j = 0; j < count; j++) {
      w->in_buf[k][j] = stream->ring[(size_t)((stream->r + j) & (IN_RING - 1)) *
                                         stream->channels +
                                     ch];
    }

    w->cycle.in[k] = w->in_buf[k];
  }

  for (int i = 0; set && i < set->n_in; i++) {
    set->in[i]->r += ready[i] ? count : 0;
  }
}

/* --- the realtime thread: a cycle ---------------------------------------- */

static void cycle(WASAPI *w, const SET *set, uint32_t count) {
  const uint32_t rate = w->cfg.rate;
  const int64_t t0 = daw_win_now();
  const int64_t len = (int64_t)count * 1000000000 / rate;
  /* the time the cycle stands for: a cycle on from the last, drawn slowly
   * to the wakes', or started over when they're apart */
  w->ref += len;
  const int64_t off = t0 - w->ref;

  if (off > len || off < -len) {
    w->ref = t0;
  }

  else {
    w->ref += off / 16;
  }

  inputs(w, set, count);
  w->cycle.midi = w->midi_buf;
  w->cycle.n_midi =
      daw_win_midi_take(w->midi, w->midi_buf, DAW_DRIVER_MIDI, w->sx_buf,
                        sizeof w->sx_buf, w->ref, count, rate);
  w->n_mout = 0;
  w->cycle.midi_out = w->mout;
  w->cycle.midi_out_cap = DAW_DRIVER_MIDI;
  w->cycle.n_midi_out = &w->n_mout;
  w->cfg.process(w->cfg.user, w->buf, count, &w->cycle);
  /* a cycle on, so the time process takes isn't in it (DAW_DRIVER_INFO's
   * midi_out_latency) */
  daw_win_midi_send(w->midi, w->mout, w->n_mout, w->ref + len, rate);
  w->cycle.load = (float)((double)(daw_win_now() - t0) / (double)len);
  uint32_t bits;
  memcpy(&bits, &w->cycle.load, sizeof bits);
  atomic_store_explicit(&w->load_bits, bits, memory_order_relaxed);
  atomic_store_explicit(&w->quantum, count, memory_order_relaxed);
  atomic_store_explicit(&w->xruns, w->cycle.xruns, memory_order_relaxed);
  atomic_fetch_add_explicit(&w->cycles, 1, memory_order_relaxed);
}

/* --- the realtime thread: the output ------------------------------------- */

static int32_t to_int(float value, double top) {
  const double x = (double)value * top;
  return (int32_t)(x >= top - 1 ? top - 1 : x <= -top ? -top : x);
}

static void put(BYTE *byte, SAMPLE sample, float value) {
  int32_t i;
  int16_t h;

  switch (sample) {
  case S_F32:
    memcpy(byte, &value, 4);
    break;
  case S_I32:
    i = to_int(value, 2147483648.0);
    memcpy(byte, &i, 4);
    break;
  case S_I24:
    i = to_int(value, 8388608.0);
    byte[0] = (BYTE)i;
    byte[1] = (BYTE)(i >> 8);
    byte[2] = (BYTE)(i >> 16);
    break;
  case S_I16:
    h = (int16_t)to_int(value, 32768.0);
    memcpy(byte, &h, 2);
    break;
  }
}

uint32_t daw_wasapi_sample_bytes(SAMPLE sample) {
  return sample == S_I16 ? 2 : sample == S_I24 ? 3 : 4;
}

/* left and right into the first two channels, the rest silent; a mono one
 * their mean */
static void write_out(const STREAM *stream, BYTE *byte, const float *buf,
                      uint32_t count) {
  const uint32_t bytes = daw_wasapi_sample_bytes(stream->sample);
  memset(byte, 0, (size_t)count * stream->channels * bytes);

  for (uint32_t i = 0; i < count;
       i++, byte += (size_t)bytes * stream->channels) {
    if (stream->channels == 1) {
      put(byte, stream->sample, 0.5f * (buf[2 * i] + buf[2 * i + 1]));
    }

    else {
      put(byte, stream->sample, buf[2 * i]);
      put(byte + bytes, stream->sample, buf[2 * i + 1]);
    }
  }
}

static int out_silence(STREAM *stream, uint32_t count) {
  BYTE *byte;
  return SUCCEEDED(
             IAudioRenderClient_GetBuffer(stream->render, count, &byte)) &&
         SUCCEEDED(IAudioRenderClient_ReleaseBuffer(
             stream->render, count, AUDCLNT_BUFFERFLAGS_SILENT));
}

/* the output's event: as many cycles as there's room for. 0: it's gone */
static int out_wake(WASAPI *w, const SET *set) {
  STREAM *stream = set->out;
  uint32_t room = stream->chunk;
  const int64_t now = daw_win_now();

  if (stream->exclusive) {
    /* two buffers taking turns: this one's ours whole; two periods since
     * the last wake, and one was played again */
    if (stream->woke && now - stream->woke >
                            (int64_t)stream->chunk * 2000000000 / w->cfg.rate) {
      w->cycle.xruns++;
    }
  }

  else {
    UINT32 pad = 0;
    if (FAILED(IAudioClient_GetCurrentPadding(stream->client, &pad))) {
      return 0;
    }

    if (stream->woke && pad == 0) {
      w->cycle.xruns++;
    }

    /* kept at a cycle and a period, whatever the endpoint's buffer */
    const uint32_t full = stream->chunk + stream->period;
    room = full > pad ? full - pad : 0;
  }

  stream->woke = now;
  for (; room >= stream->chunk; room -= stream->chunk) {
    cycle(w, set, stream->chunk);
    BYTE *byte;

    if (FAILED(IAudioRenderClient_GetBuffer(stream->render, stream->chunk,
                                            &byte))) {
      return 0;
    }

    write_out(stream, byte, w->buf, stream->chunk);
    if (FAILED(IAudioRenderClient_ReleaseBuffer(stream->render, stream->chunk,
                                                0))) {
      return 0;
    }
  }

  return 1;
}

void *daw_wasapi_run(void *data) {
  WASAPI *w = data;
  const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  daw_driver_rt_thread();
  SET *set = NULL;
  int64_t due = daw_win_now();
  const uint32_t idle =
      w->cfg.quantum < MAX_FRAMES ? w->cfg.quantum : MAX_FRAMES;

  while (!atomic_load(&w->stop_rt)) {
    SET *nx = atomic_exchange(&w->next, NULL);
    if (nx) {
      set = nx;
      SetEvent(w->ack);
    }

    STREAM *stream = set ? set->out : NULL;
    if (!stream || atomic_load(&stream->lost)) {
      /* by the clock */
      const int64_t now = daw_win_now();
      if (now - due > 100000000 || due - now > 1000000000) {
        due = now;
      }

      cycle(w, set, idle);
      due += (int64_t)idle * 1000000000 / w->cfg.rate;
      daw_os_sleep_until(due);
      continue;
    }

    int ok = 1;
    if (!stream->started) {
      ok = out_silence(stream,
                       stream->exclusive ? stream->buffer : stream->period) &&
           SUCCEEDED(IAudioClient_Start(stream->client));
      stream->started = ok;
    }

    if (ok) {
      const HANDLE h[2] = {w->wake, stream->event};
      const DWORD ready = WaitForMultipleObjects(2, h, FALSE, 1000);

      if (ready == WAIT_OBJECT_0) {
        continue;
      }

      ok = ready == WAIT_OBJECT_0 + 1 && out_wake(w, set);
    }

    if (!ok) {
      atomic_store(&stream->lost, 1);
      due = daw_win_now();
      SetEvent(w->poke);
    }
  }

  if (SUCCEEDED(com)) {
    CoUninitialize();
  }

  return NULL;
}
