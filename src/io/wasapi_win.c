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

/* s to the realtime thread, which lets go of the set before */
static void publish(WASAPI *w, SET *s) {
  ResetEvent(w->ack);
  atomic_store(&w->next, s);
  SetEvent(w->wake);
  WaitForSingleObject(w->ack, INFINITE); /* a cycle at most: it always runs */
  SET *old = w->set;
  w->set = s;
  if (!old) {
    return;
  }
  if (old->out && old->out != s->out) {
    daw_wasapi_close(old->out);
  }
  for (int i = 0; i < old->n_in; i++) {
    int kept = 0;
    for (int k = 0; k < s->n_in; k++) {
      kept |= s->in[k] == old->in[i];
    }
    if (!kept) {
      daw_wasapi_close(old->in[i]);
    }
  }
  free(old);
}

static IMMDevice *default_dev(WASAPI *w, EDataFlow flow) {
  IMMDevice *d = NULL;
  return SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(w->devs, flow,
                                                               eConsole, &d))
             ? d
             : NULL;
}

/* the device by its id's UTF-8; NULL not there, or not plugged in */
static IMMDevice *dev_by_id(WASAPI *w, const char *id) {
  WCHAR wide[128];
  IMMDevice *d = NULL;
  DWORD state = 0;
  if (!MultiByteToWideChar(CP_UTF8, 0, id, -1, wide, 128) ||
      FAILED(IMMDeviceEnumerator_GetDevice(w->devs, wide, &d))) {
    return NULL;
  }
  if (FAILED(IMMDevice_GetState(d, &state)) || state != DEVICE_STATE_ACTIVE) {
    IMMDevice_Release(d);
    return NULL;
  }
  return d;
}

static void list_sources(WASAPI *w) {
  static const DAW_DRIVER_SOURCE NONE;
  DAW_DRIVER_SOURCE src[DAW_DRIVER_SOURCES];
  size_t n = 0;
  char def[128] = "";
  IMMDevice *d = default_dev(w, eCapture);
  if (d) {
    daw_wasapi_dev_id(d, def, sizeof def);
    IMMDevice_Release(d);
  }
  IMMDeviceCollection *all = NULL;
  UINT count = 0;
  if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(
          w->devs, eCapture, DEVICE_STATE_ACTIVE, &all))) {
    IMMDeviceCollection_GetCount(all, &count);
  }
  for (UINT i = 0; i < count && n < DAW_DRIVER_SOURCES; i++) {
    IAudioClient *c = NULL;
    WAVEFORMATEX *mix = NULL;
    if (FAILED(IMMDeviceCollection_Item(all, i, &d))) {
      continue;
    }
    src[n] = NONE;
    if (daw_wasapi_dev_id(d, src[n].name, sizeof src[n].name) &&
        SUCCEEDED(daw_wasapi_activate(d, &c)) &&
        SUCCEEDED(IAudioClient_GetMixFormat(c, &mix))) {
      daw_wasapi_dev_desc(d, src[n].desc, sizeof src[n].desc);
      src[n].channels = mix->nChannels < DAW_DRIVER_CHANNELS
                            ? mix->nChannels
                            : DAW_DRIVER_CHANNELS;
      src[n].is_default = strcmp(src[n].name, def) == 0;
      n++;
    }
    CoTaskMemFree(mix);
    if (c) {
      IAudioClient_Release(c);
    }
    IMMDevice_Release(d);
  }
  if (all) {
    IMMDeviceCollection_Release(all);
  }
  pthread_mutex_lock(&w->lock);
  memcpy(w->src, src, n * sizeof src[0]);
  w->n_src = n;
  pthread_mutex_unlock(&w->lock);
}

/* the output for the next set: the one there while it's the default and
 * runs, else the default opened; NULL and why */
static STREAM *want_out(WASAPI *w, char *err, size_t errlen) {
  STREAM *now = w->set ? w->set->out : NULL;
  char id[128] = "";
  IMMDevice *d = default_dev(w, eRender);
  if (!d) {
    snprintf(err, errlen, "no output device");
    return NULL;
  }
  daw_wasapi_dev_id(d, id, sizeof id);
  if (!now || strcmp(now->id, id) != 0) {
    now = daw_wasapi_open(w, d, 1, err, errlen);
  }
  IMMDevice_Release(d);
  return now;
}

/* the inputs the patch names into s: kept open, or opened */
static void want_in(WASAPI *w, SET *s, const DAW_DRIVER_PATCH *patch) {
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    s->slot[k].in = -1;
    if (!patch[k].name[0]) {
      continue;
    }
    int at = -1;
    for (int i = 0; i < s->n_in && at < 0; i++) {
      at = strcmp(s->in[i]->id, patch[k].name) == 0 ? i : -1;
    }
    if (at < 0) {
      STREAM *c = NULL;
      for (int i = 0; w->set && i < w->set->n_in && !c; i++) {
        c = strcmp(w->set->in[i]->id, patch[k].name) == 0 ? w->set->in[i]
                                                          : NULL;
      }
      IMMDevice *d = c ? NULL : dev_by_id(w, patch[k].name);
      if (d) {
        char err[128];
        c = daw_wasapi_open(w, d, 0, err, sizeof err);
        IMMDevice_Release(d);
      }
      if (!c) {
        continue; /* silent; tried again when devices change */
      }
      at = s->n_in;
      s->in[s->n_in++] = c;
    }
    if (patch[k].channel < s->in[at]->channels) {
      s->slot[k].in = at;
      s->slot[k].channel = patch[k].channel;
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
  SET *s = lost ? calloc(1, sizeof *s) : NULL;
  if (!s) {
    return;
  }
  s->out = old->out && !atomic_load(&old->out->lost) ? old->out : NULL;
  int moved[DAW_DRIVER_INPUTS];
  for (int i = 0; i < old->n_in; i++) {
    moved[i] = atomic_load(&old->in[i]->lost) ? -1 : s->n_in;
    if (moved[i] >= 0) {
      s->in[s->n_in++] = old->in[i];
    }
  }
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    s->slot[k] = old->slot[k];
    s->slot[k].in = old->slot[k].in < 0 ? -1 : moved[old->slot[k].in];
  }
  publish(w, s);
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
  SET *s = calloc(1, sizeof *s);
  if (!s) {
    return 1;
  }
  char err[128] = "";
  s->out = want_out(w, err, sizeof err);
  want_in(w, s, patch);
  /* its own numbers, read before it's the realtime thread's */
  const STREAM *o = s->out;
  uint32_t out_lat = 0, in_lat[DAW_DRIVER_INPUTS] = {0};
  const uint32_t chunk = o ? o->chunk : w->cfg.quantum;
  char state[96];
  if (o) {
    out_lat = o->period + o->latency;
    snprintf(state, sizeof state, "streaming, %.50s%s, %u + %u", o->desc,
             o->exclusive ? " (exclusive)" : "", o->chunk, o->period);
  } else {
    snprintf(state, sizeof state, "error: %.80s", err);
  }
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    const STREAM *c = s->slot[k].in >= 0 ? s->in[s->slot[k].in] : NULL;
    in_lat[k] = c ? chunk + c->period + c->latency : 0;
  }
  publish(w, s);
  pthread_mutex_lock(&w->lock);
  w->out_latency = out_lat;
  memcpy(w->in_latency, in_lat, sizeof in_lat);
  memcpy(w->state, state, sizeof state);
  memcpy(w->error, err, sizeof err);
  pthread_mutex_unlock(&w->lock);
  return !o;
}

/* --- the control thread: what Windows tells ------------------------------ */

typedef struct {
  IMMNotificationClient com;
  WASAPI *w;
} NOTIFY;

static HRESULT told(IMMNotificationClient *c) {
  WASAPI *w = ((NOTIFY *)(void *)c)->w;
  atomic_store(&w->devices, 1);
  SetEvent(w->poke);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE n_query(IMMNotificationClient *c, REFIID id,
                                         void **out) {
  const int ours = IsEqualGUID(id, &IID_IUnknown) ||
                   IsEqualGUID(id, &IID_IMMNotificationClient);
  *out = ours ? c : NULL;
  return ours ? S_OK : E_NOINTERFACE;
}

/* the control thread's own frame holds it, past its unregistering */
static ULONG STDMETHODCALLTYPE n_ref(IMMNotificationClient *c) {
  (void)c;
  return 1;
}

static HRESULT STDMETHODCALLTYPE n_state(IMMNotificationClient *c, LPCWSTR id,
                                         DWORD state) {
  (void)id;
  (void)state;
  return told(c);
}

static HRESULT STDMETHODCALLTYPE n_dev(IMMNotificationClient *c, LPCWSTR id) {
  (void)id;
  return told(c);
}

static HRESULT STDMETHODCALLTYPE n_default(IMMNotificationClient *c,
                                           EDataFlow flow, ERole role,
                                           LPCWSTR id) {
  (void)flow;
  (void)role;
  (void)id;
  return told(c);
}

static HRESULT STDMETHODCALLTYPE n_value(IMMNotificationClient *c, LPCWSTR id,
                                         const PROPERTYKEY key) {
  (void)c;
  (void)id;
  (void)key;
  return S_OK;
}

static IMMNotificationClientVtbl NOTIFY_VTBL = {
    n_query, n_ref, n_ref, n_state, n_dev, n_dev, n_default, n_value};

static void *control_run(void *v) {
  WASAPI *w = v;
  const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  NOTIFY note = {{&NOTIFY_VTBL}, w};
  if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                              &IID_IMMDeviceEnumerator, (void **)&w->devs))) {
    w->devs = NULL;
    snprintf(w->error, sizeof w->error, "no audio in this Windows");
    SetEvent(w->ready);
  } else {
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

static void wa_close(void *d) {
  WASAPI *w = d;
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

static void *open_kind(const DAW_DRIVER_CONFIG *cfg, int exclusive, char *err,
                       size_t errlen) {
  if (cfg->rate == 0 || cfg->quantum == 0 || cfg->quantum > MAX_FRAMES) {
    snprintf(err, errlen, "no rate or quantum");
    return NULL;
  }
  WASAPI *w = calloc(1, sizeof *w);
  if (!w) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  w->cfg = *cfg;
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
  w->midi = daw_win_midi_new(cfg->midi_in);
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

static void *wa_open(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen) {
  return open_kind(cfg, 0, err, errlen);
}

static void *wa_open_exclusive(const DAW_DRIVER_CONFIG *cfg, char *err,
                               size_t errlen) {
  return open_kind(cfg, 1, err, errlen);
}

/* the same period throughout: another would be another stream, and a gap
 * in what still rings */
static void wa_active(void *d, int active) {
  (void)d;
  (void)active;
}

static void wa_info(void *d, DAW_DRIVER_INFO *info) {
  WASAPI *w = d;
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

static size_t wa_sources(void *d, DAW_DRIVER_SOURCE *out, size_t max) {
  WASAPI *w = d;
  pthread_mutex_lock(&w->lock);
  const size_t n = w->n_src < max ? w->n_src : max;
  memcpy(out, w->src, n * sizeof out[0]);
  pthread_mutex_unlock(&w->lock);
  return n;
}

static void wa_patch(void *d, const DAW_DRIVER_PATCH *patch, size_t n) {
  WASAPI *w = d;
  pthread_mutex_lock(&w->lock);
  memset(w->patch, 0, sizeof w->patch);
  for (size_t k = 0; k < n && k < DAW_DRIVER_INPUTS; k++) {
    w->patch[k] = patch[k];
  }
  pthread_mutex_unlock(&w->lock);
  SetEvent(w->poke);
}

/* a live pool's worker: realtime from its start (win_internal.h) */
static int wa_thread(void *d, pthread_t *t, void *(*fn)(void *), void *arg) {
  (void)d;
  return daw_win_thread(t, fn, arg);
}

static void wa_realtime(void *d, pthread_t t) {
  (void)d;
  (void)t; /* it is, or was refused; driver.c looks */
}

static void wa_midi_inputs(void *d, char *buf, size_t len) {
  daw_win_midi_inputs(((WASAPI *)d)->midi, buf, len);
}

static size_t wa_midi_ports(void *d, DAW_DRIVER_PORT *out, size_t max) {
  (void)d;
  return daw_win_midi_ports(out, max);
}

static void wa_midi_patch(void *d, const char *const *names, size_t n) {
  daw_win_midi_patch(((WASAPI *)d)->midi, names, n);
}

static size_t wa_midi_sources(void *d, DAW_DRIVER_PORT *out, size_t max) {
  return ((WASAPI *)d)->cfg.midi_in ? daw_win_midi_sources(out, max) : 0;
}

static void wa_midi_in_patch(void *d, const char *const *names, size_t n) {
  daw_win_midi_in_patch(((WASAPI *)d)->midi, names, n);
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
