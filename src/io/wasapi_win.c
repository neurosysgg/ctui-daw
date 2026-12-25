/* The WASAPI driver: "wasapi" (shared: Windows' mixer, other programs heard
 * beside us) and "wasapi-exclusive" (the output device ours alone, at its
 * own smallest buffers). MIDI is WinMM's (winmm_win.c).
 *
 * Two threads. The realtime one (MMCSS) waits for the output's event and
 * runs the cycles; the control one owns COM: it opens and closes the
 * endpoints, follows the default output, keeps the inputs' list, and hands
 * the realtime side a SET of what's open now, taking back the one before
 * once that's let go (publish()). Without an output -- none there, or it was
 * unplugged -- the cycles go on by the clock, so the engine never stands
 * still, and the control thread looks again once a second.
 *
 * The rate is the project's: where Windows' mixer runs at another it
 * converts (AUTOCONVERTPCM); exclusive needs the device to take it. Shared
 * takes IAudioClient3's small periods when the rates agree and the device
 * has them, else the engine's 10 ms.
 *
 * Inputs are shared streams in both kinds, one a device, read by the
 * output's cycles. A device on a clock of its own drifts against the
 * output's: a ring takes it up, and slips when it has run a period or two
 * out (nothing slips between two ends of one interface). */
#include "wasapi_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the control thread: what's open ------------------------------------- */

/* `set` to the realtime thread, which lets go of the set before */
static void publish(WASAPI *w, SET *set) {
  ResetEvent(w->ack);
  atomic_store(&w->next, set);
  SetEvent(w->wake);
  WaitForSingleObject(w->ack, INFINITE); /* a cycle at most: it always runs */
  SET *old = w->set;

  w->set = set;
  if (!old) {
    return;
  }

  if (old->out && old->out != set->out) {
    daw_wasapi_close(old->out);
  }

  for (int i = 0; i < old->n_in; i++) {
    int kept = 0;
    for (int k = 0; k < set->n_in; k++) {
      kept |= set->in[k] == old->in[i];
    }

    if (!kept) {
      daw_wasapi_close(old->in[i]);
    }
  }

  free(old);
}

static IMMDevice *default_dev(WASAPI *w, EDataFlow flow) {
  IMMDevice *device = NULL;
  return SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(
             w->devs, flow, eConsole, &device))
             ? device
             : NULL;
}

/* the device by its id's UTF-8; NULL not there, or not plugged in */
static IMMDevice *dev_by_id(WASAPI *w, const char *id) {
  WCHAR wide[128];
  IMMDevice *device = NULL;
  DWORD state = 0;

  if (!MultiByteToWideChar(CP_UTF8, 0, id, -1, wide, 128) ||
      FAILED(IMMDeviceEnumerator_GetDevice(w->devs, wide, &device))) {
    return NULL;
  }

  if (FAILED(IMMDevice_GetState(device, &state)) ||
      state != DEVICE_STATE_ACTIVE) {
    IMMDevice_Release(device);
    return NULL;
  }

  return device;
}

static void list_sources(WASAPI *w) {
  static const DAW_DRIVER_SOURCE NONE;
  DAW_DRIVER_SOURCE sources[DAW_DRIVER_SOURCES];
  size_t total = 0;
  char default_text[128] = "";
  IMMDevice *device = default_dev(w, eCapture);

  if (device) {
    daw_wasapi_dev_id(device, default_text, sizeof default_text);
    IMMDevice_Release(device);
  }

  IMMDeviceCollection *all = NULL;
  UINT count = 0;

  if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(
          w->devs, eCapture, DEVICE_STATE_ACTIVE, &all))) {
    IMMDeviceCollection_GetCount(all, &count);
  }

  for (UINT i = 0; i < count && total < DAW_DRIVER_SOURCES; i++) {
    IAudioClient *client = NULL;
    WAVEFORMATEX *mix = NULL;

    if (FAILED(IMMDeviceCollection_Item(all, i, &device))) {
      continue;
    }

    sources[total] = NONE;
    if (daw_wasapi_dev_id(device, sources[total].name,
                          sizeof sources[total].name) &&
        SUCCEEDED(daw_wasapi_activate(device, &client)) &&
        SUCCEEDED(IAudioClient_GetMixFormat(client, &mix))) {
      daw_wasapi_dev_desc(device, sources[total].desc,
                          sizeof sources[total].desc);
      sources[total].channels = mix->nChannels < DAW_DRIVER_CHANNELS
                                    ? mix->nChannels
                                    : DAW_DRIVER_CHANNELS;
      sources[total].is_default =
          strcmp(sources[total].name, default_text) == 0;
      total++;
    }

    CoTaskMemFree(mix);
    if (client) {
      IAudioClient_Release(client);
    }

    IMMDevice_Release(device);
  }

  if (all) {
    IMMDeviceCollection_Release(all);
  }

  pthread_mutex_lock(&w->lock);
  memcpy(w->src, sources, total * sizeof sources[0]);
  w->n_src = total;
  pthread_mutex_unlock(&w->lock);
}

/* the output for the next set: the one there while it's the default and
 * runs, else the default opened; NULL and why */
static STREAM *want_out(WASAPI *w, char *err, size_t errlen) {
  STREAM *now = w->set ? w->set->out : NULL;
  char id[128] = "";
  IMMDevice *device = default_dev(w, eRender);

  if (!device) {
    snprintf(err, errlen, "no output device");
    return NULL;
  }

  daw_wasapi_dev_id(device, id, sizeof id);
  if (!now || strcmp(now->id, id) != 0) {
    now = daw_wasapi_open(w, device, 1, err, errlen);
  }

  IMMDevice_Release(device);
  return now;
}

/* the inputs the patch names into `set`: kept open, or opened */
static void want_in(WASAPI *w, SET *set, const DAW_DRIVER_PATCH *patch) {
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    set->slot[k].in = -1;
    if (!patch[k].name[0]) {
      continue;
    }

    int at = -1;
    for (int i = 0; i < set->n_in && at < 0; i++) {
      at = strcmp(set->in[i]->id, patch[k].name) == 0 ? i : -1;
    }

    if (at < 0) {
      STREAM *stream = NULL;
      for (int i = 0; w->set && i < w->set->n_in && !stream; i++) {
        stream = strcmp(w->set->in[i]->id, patch[k].name) == 0 ? w->set->in[i]
                                                               : NULL;
      }

      IMMDevice *device = stream ? NULL : dev_by_id(w, patch[k].name);
      if (device) {
        char err[128];
        stream = daw_wasapi_open(w, device, 0, err, sizeof err);
        IMMDevice_Release(device);
      }

      if (!stream) {
        continue; /* silent; tried again when devices change */
      }

      at = set->n_in;
      set->in[set->n_in++] = stream;
    }

    if (patch[k].channel < set->in[at]->channels) {
      set->slot[k].in = at;
      set->slot[k].channel = patch[k].channel;
    }
  }
}

/* what's lost let go of: a device is closed before it's opened again */
static void drop_lost(WASAPI *w) {
  const SET *old = w->set;
  int lost = old && old->out && atomic_load(&old->out->lost);

  for (int i = 0; old && i < old->n_in; i++) {
    lost |= atomic_load(&old->in[i]->lost);
  }

  SET *set = lost ? calloc(1, sizeof *set) : NULL;
  if (!set) {
    return;
  }

  set->out = old->out && !atomic_load(&old->out->lost) ? old->out : NULL;
  int moved[DAW_DRIVER_INPUTS];

  for (int i = 0; i < old->n_in; i++) {
    moved[i] = atomic_load(&old->in[i]->lost) ? -1 : set->n_in;
    if (moved[i] >= 0) {
      set->in[set->n_in++] = old->in[i];
    }
  }

  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    set->slot[k] = old->slot[k];
    set->slot[k].in = old->slot[k].in < 0 ? -1 : moved[old->slot[k].in];
  }

  publish(w, set);
}

/* the endpoints as they should be now. Whether to look again shortly */
static int reconcile(WASAPI *w) {
  DAW_DRIVER_PATCH patch[DAW_DRIVER_INPUTS];
  pthread_mutex_lock(&w->lock);
  memcpy(patch, w->patch, sizeof patch);
  pthread_mutex_unlock(&w->lock);

  if (atomic_exchange(&w->devices, 0)) {
    list_sources(w);
  }

  drop_lost(w);
  SET *set = calloc(1, sizeof *set);

  if (!set) {
    return 1;
  }

  char err[128] = "";
  set->out = want_out(w, err, sizeof err);
  want_in(w, set, patch);
  /* its own numbers, read before it's the realtime thread's */
  const STREAM *stream = set->out;
  uint32_t out_lat = 0;
  uint32_t in_lat[DAW_DRIVER_INPUTS] = {0};
  const uint32_t chunk = stream ? stream->chunk : w->cfg.quantum;
  char state[96];

  if (stream) {
    out_lat = stream->period + stream->latency;
    snprintf(state, sizeof state, "streaming, %.50s%s, %u + %u", stream->desc,
             stream->exclusive ? " (exclusive)" : "", stream->chunk,
             stream->period);
  }

  else {
    snprintf(state, sizeof state, "error: %.80s", err);
  }

  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    const STREAM *other_stream =
        set->slot[k].in >= 0 ? set->in[set->slot[k].in] : NULL;
    in_lat[k] =
        other_stream ? chunk + other_stream->period + other_stream->latency : 0;
  }

  publish(w, set);
  pthread_mutex_lock(&w->lock);
  w->out_latency = out_lat;
  memcpy(w->in_latency, in_lat, sizeof in_lat);
  memcpy(w->state, state, sizeof state);
  memcpy(w->error, err, sizeof err);
  pthread_mutex_unlock(&w->lock);

  return !stream;
}

/* --- the control thread: what Windows tells ------------------------------ */

typedef struct {
  IMMNotificationClient com;
  WASAPI *w;
} NOTIFY;

static HRESULT told(IMMNotificationClient *client) {
  WASAPI *w = ((NOTIFY *)(void *)client)->w;
  atomic_store(&w->devices, 1);
  SetEvent(w->poke);

  return S_OK;
}

static HRESULT STDMETHODCALLTYPE n_query(IMMNotificationClient *client,
                                         REFIID id, void **out) {
  const int ours = IsEqualGUID(id, &IID_IUnknown) ||
                   IsEqualGUID(id, &IID_IMMNotificationClient);
  *out = ours ? client : NULL;
  return ours ? S_OK : E_NOINTERFACE;
}

/* the control thread's own frame holds it, past its unregistering */
static ULONG STDMETHODCALLTYPE n_ref(IMMNotificationClient *client) {
  (void)client;
  return 1;
}

static HRESULT STDMETHODCALLTYPE n_state(IMMNotificationClient *client,
                                         LPCWSTR id, DWORD state) {
  (void)id;
  (void)state;
  return told(client);
}

static HRESULT STDMETHODCALLTYPE n_dev(IMMNotificationClient *client,
                                       LPCWSTR id) {
  (void)id;
  return told(client);
}

static HRESULT STDMETHODCALLTYPE n_default(IMMNotificationClient *client,
                                           EDataFlow flow, ERole role,
                                           LPCWSTR id) {
  (void)flow;
  (void)role;
  (void)id;

  return told(client);
}

static HRESULT STDMETHODCALLTYPE n_value(IMMNotificationClient *client,
                                         LPCWSTR id, const PROPERTYKEY key) {
  (void)client;
  (void)id;
  (void)key;

  return S_OK;
}

static IMMNotificationClientVtbl NOTIFY_VTBL = {
    n_query, n_ref, n_ref, n_state, n_dev, n_dev, n_default, n_value};

static void *control_run(void *data) {
  WASAPI *w = data;
  const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  NOTIFY note = {{&NOTIFY_VTBL}, w};

  if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                              &IID_IMMDeviceEnumerator, (void **)&w->devs))) {
    w->devs = NULL;
    snprintf(w->error, sizeof w->error, "no audio in this Windows");
    SetEvent(w->ready);
  }

  else {
    IMMDeviceEnumerator_RegisterEndpointNotificationCallback(w->devs,
                                                             &note.com);
    atomic_store(&w->devices, 1);

    while (!atomic_load(&w->stop_control)) {
      const int again = reconcile(w);
      SetEvent(w->ready);
      WaitForSingleObject(w->poke, again ? LOOK_MS : INFINITE);
    }

    IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(w->devs,
                                                               &note.com);
    SET *none = calloc(1, sizeof *none);

    if (none) {
      for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
        none->slot[k].in = -1;
      }

      publish(w, none);
    }

    IMMDeviceEnumerator_Release(w->devs);
  }

  if (SUCCEEDED(com)) {
    CoUninitialize();
  }

  return NULL;
}

/* --- the driver ----------------------------------------------------------- */

static void wa_close(void *ctx) {
  WASAPI *w = ctx;
  if (w->has_control) {
    atomic_store(&w->stop_control, 1);
    SetEvent(w->poke);
    pthread_join(w->control, NULL);
  }

  if (w->has_rt) {
    atomic_store(&w->stop_rt, 1);
    SetEvent(w->wake);
    pthread_join(w->rt, NULL);
  }

  daw_win_midi_free(w->midi);
  free(w->set);
  const HANDLE h[] = {w->wake, w->ack, w->poke, w->ready};

  for (size_t i = 0; i < sizeof h / sizeof h[0]; i++) {
    if (h[i]) {
      CloseHandle(h[i]);
    }
  }

  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    free(w->in_buf[k]);
  }

  free(w->buf);
  pthread_mutex_destroy(&w->lock);
  free(w);
}

static void *open_kind(const DAW_DRIVER_CONFIG *config, int exclusive,
                       char *err, size_t errlen) {
  if (config->rate == 0 || config->quantum == 0 ||
      config->quantum > MAX_FRAMES) {
    snprintf(err, errlen, "no rate or quantum");
    return NULL;
  }

  WASAPI *w = calloc(1, sizeof *w);
  if (!w) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  w->cfg = *config;
  w->exclusive = exclusive;
  pthread_mutex_init(&w->lock, NULL);
  int ok = 1;

  w->buf = calloc((size_t)MAX_FRAMES * 2, sizeof(float));
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    w->in_buf[k] = calloc(MAX_FRAMES, sizeof(float));
    ok = ok && w->in_buf[k];
  }

  w->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
  w->ack = CreateEventW(NULL, FALSE, FALSE, NULL);
  w->poke = CreateEventW(NULL, FALSE, FALSE, NULL);
  w->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
  w->midi = daw_win_midi_new(config->midi_in);
  ok = ok && w->buf && w->wake && w->ack && w->poke && w->ready && w->midi;
  ok = ok && (w->has_rt = daw_win_thread(&w->rt, daw_wasapi_run, w) == 0);
  ok = ok && (w->has_control =
                  pthread_create(&w->control, NULL, control_run, w) == 0);

  if (!ok) {
    snprintf(err, errlen, "WASAPI: out of memory");
    wa_close(w);
    return NULL;
  }

  WaitForSingleObject(w->ready, INFINITE);
  /* a device that refuses is said now; none at all is waited for */
  pthread_mutex_lock(&w->lock);
  const int refused = w->error[0] && strcmp(w->error, "no output device") != 0;

  if (refused) {
    snprintf(err, errlen, "WASAPI: %s", w->error);
  }

  pthread_mutex_unlock(&w->lock);
  if (refused) {
    wa_close(w);
    return NULL;
  }

  return w;
}

static void *wa_open(const DAW_DRIVER_CONFIG *config, char *err,
                     size_t errlen) {
  return open_kind(config, 0, err, errlen);
}

static void *wa_open_exclusive(const DAW_DRIVER_CONFIG *config, char *err,
                               size_t errlen) {
  return open_kind(config, 1, err, errlen);
}

/* the same period throughout: another would be another stream, and a gap
 * in what still rings */
static void wa_active(void *ctx, int active) {
  (void)ctx;
  (void)active;
}

static void wa_info(void *ctx, DAW_DRIVER_INFO *info) {
  WASAPI *w = ctx;
  memset(info, 0, sizeof *info);
  const uint32_t bits =
      atomic_load_explicit(&w->load_bits, memory_order_relaxed);

  memcpy(&info->load, &bits, sizeof info->load);
  info->rate = w->cfg.rate;
  info->quantum = atomic_load_explicit(&w->quantum, memory_order_relaxed);
  info->midi_out_latency = info->quantum;
  info->xruns = atomic_load_explicit(&w->xruns, memory_order_relaxed);
  info->cycles = atomic_load_explicit(&w->cycles, memory_order_relaxed);
  pthread_mutex_lock(&w->lock);
  info->out_latency = w->out_latency;
  memcpy(info->in_latency, w->in_latency, sizeof info->in_latency);
  memcpy(info->state, w->state, sizeof info->state);
  pthread_mutex_unlock(&w->lock);
}

static size_t wa_sources(void *ctx, DAW_DRIVER_SOURCE *out, size_t max) {
  WASAPI *w = ctx;
  pthread_mutex_lock(&w->lock);
  const size_t n_src = w->n_src < max ? w->n_src : max;

  memcpy(out, w->src, n_src * sizeof out[0]);
  pthread_mutex_unlock(&w->lock);
  return n_src;
}

static void wa_patch(void *ctx, const DAW_DRIVER_PATCH *patch, size_t count) {
  WASAPI *w = ctx;
  pthread_mutex_lock(&w->lock);
  memset(w->patch, 0, sizeof w->patch);

  for (size_t k = 0; k < count && k < DAW_DRIVER_INPUTS; k++) {
    w->patch[k] = patch[k];
  }

  pthread_mutex_unlock(&w->lock);
  SetEvent(w->poke);
}

/* a live pool's worker: realtime from its start (win_internal.h) */
static int wa_thread(void *ctx, pthread_t *pthread, void *(*fn)(void *),
                     void *arg) {
  (void)ctx;
  return daw_win_thread(pthread, fn, arg);
}

static void wa_realtime(void *ctx, pthread_t pthread) {
  (void)ctx;
  (void)pthread; /* it is, or was refused; driver.c looks */
}

static void wa_midi_inputs(void *ctx, char *buf, size_t len) {
  daw_win_midi_inputs(((WASAPI *)ctx)->midi, buf, len);
}

static size_t wa_midi_ports(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  (void)ctx;
  return daw_win_midi_ports(out, max);
}

static void wa_midi_patch(void *ctx, const char *const *names, size_t count) {
  daw_win_midi_patch(((WASAPI *)ctx)->midi, names, count);
}

static size_t wa_midi_sources(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  return ((WASAPI *)ctx)->cfg.midi_in ? daw_win_midi_sources(out, max) : 0;
}

static void wa_midi_in_patch(void *ctx, const char *const *names,
                             size_t count) {
  daw_win_midi_in_patch(((WASAPI *)ctx)->midi, names, count);
}

const DAW_DRIVER_KIND daw_driver_wasapi = {
    wa_open,         wa_close,      wa_active,     wa_info,
    wa_midi_inputs,  wa_sources,    wa_patch,      wa_thread,
    wa_realtime,     wa_midi_ports, wa_midi_patch, wa_midi_sources,
    wa_midi_in_patch};

const DAW_DRIVER_KIND daw_driver_wasapi_exclusive = {
    wa_open_exclusive, wa_close,      wa_active,     wa_info,
    wa_midi_inputs,    wa_sources,    wa_patch,      wa_thread,
    wa_realtime,       wa_midi_ports, wa_midi_patch, wa_midi_sources,
    wa_midi_in_patch};
