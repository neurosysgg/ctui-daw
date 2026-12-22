/* The WASAPI driver's endpoints opened: the formats and periods they take
 * (wasapi_win.c). */
#include "wasapi_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT and _PCM: mingw's libraries lack them */
static const GUID SUB_FLOAT = {
    3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
static const GUID SUB_PCM = {
    1, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};

/* --- the control thread: opening ----------------------------------------- */

static void utf8(const WCHAR *s, char *out, size_t cap) {
  out[0] = '\0';
  if (s && !WideCharToMultiByte(CP_UTF8, 0, s, -1, out, (int)cap, NULL, NULL)) {
    out[cap - 1] = '\0';
  }
}

int daw_wasapi_dev_id(IMMDevice *d, char *out, size_t cap) {
  WCHAR *id = NULL;
  out[0] = '\0';
  if (SUCCEEDED(IMMDevice_GetId(d, &id))) {
    utf8(id, out, cap);
    CoTaskMemFree(id);
  }
  return out[0] != '\0';
}

void daw_wasapi_dev_desc(IMMDevice *d, char *out, size_t cap) {
  IPropertyStore *ps = NULL;
  out[0] = '\0';
  if (SUCCEEDED(IMMDevice_OpenPropertyStore(d, STGM_READ, &ps))) {
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(IPropertyStore_GetValue(ps, &PKEY_Device_FriendlyName, &v)) &&
        v.vt == VT_LPWSTR) {
      utf8(v.pwszVal, out, cap);
    }
    PropVariantClear(&v);
    IPropertyStore_Release(ps);
  }
  if (!out[0]) {
    snprintf(out, cap, "Audio device");
  }
}

HRESULT daw_wasapi_activate(IMMDevice *d, IAudioClient **c) {
  if (*c) {
    IAudioClient_Release(*c); /* a refused Initialize leaves it spent */
    *c = NULL;
  }
  return IMMDevice_Activate(d, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)c);
}

static WAVEFORMATEXTENSIBLE format(uint32_t rate, uint32_t channels, DWORD mask,
                                   SAMPLE s, WORD valid) {
  WAVEFORMATEXTENSIBLE f = {0};
  const WORD bytes = (WORD)daw_wasapi_sample_bytes(s);
  f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  f.Format.nChannels = (WORD)channels;
  f.Format.nSamplesPerSec = rate;
  f.Format.wBitsPerSample = (WORD)(8 * bytes);
  f.Format.nBlockAlign = (WORD)(channels * bytes);
  f.Format.nAvgBytesPerSec = rate * f.Format.nBlockAlign;
  f.Format.cbSize = sizeof f - sizeof f.Format;
  f.Samples.wValidBitsPerSample = valid;
  f.dwChannelMask = mask;
  f.SubFormat = s == S_F32 ? SUB_FLOAT : SUB_PCM;
  return f;
}

static DWORD default_mask(uint32_t channels) {
  return channels == 1   ? SPEAKER_FRONT_CENTER
         : channels == 2 ? SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                         : 0;
}

static int is_f32(const WAVEFORMATEX *f) {
  return f->wBitsPerSample == 32 &&
         (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
          (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
           IsEqualGUID(&((const WAVEFORMATEXTENSIBLE *)f)->SubFormat,
                       &SUB_FLOAT)));
}

static uint32_t frames_of(REFERENCE_TIME t, uint32_t rate) {
  return (uint32_t)((t * rate + 5000000) / 10000000);
}

static REFERENCE_TIME time_of(uint32_t frames, uint32_t rate) {
  return ((REFERENCE_TIME)frames * 10000000 + rate / 2) / rate;
}

static uint32_t up_to(uint32_t v, uint32_t step) {
  return step ? (v + step - 1) / step * step : v;
}

/* IAudioClient3's small periods: 1 when the stream has one */
static int open_small(const WASAPI *w, STREAM *s, const WAVEFORMATEX *mix) {
  IAudioClient3 *c3 = NULL;
  UINT32 def, step, min, max, buffer = 0;
  if (mix->nSamplesPerSec != w->cfg.rate || !is_f32(mix) ||
      FAILED(IAudioClient_QueryInterface(s->client, &IID_IAudioClient3,
                                         (void **)&c3))) {
    return 0;
  }
  int ok = SUCCEEDED(IAudioClient3_GetSharedModeEnginePeriod(
               c3, mix, &def, &step, &min, &max)) &&
           w->cfg.quantum <= max;
  if (ok) {
    const uint32_t want = up_to(w->cfg.quantum, step);
    const uint32_t p = want < min ? min : want > max ? max : want;
    ok = SUCCEEDED(IAudioClient3_InitializeSharedAudioStream(
             c3, s->event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0, p, mix,
             NULL)) &&
         SUCCEEDED(IAudioClient_GetBufferSize(s->client, &buffer)) &&
         buffer >= 2 * p;
    s->period = s->chunk = p;
    s->buffer = buffer;
  }
  IAudioClient3_Release(c3);
  return ok;
}

static HRESULT open_shared(const WASAPI *w, STREAM *s, IMMDevice *d) {
  const uint32_t rate = w->cfg.rate;
  WAVEFORMATEX *mix = NULL;
  HRESULT hr = daw_wasapi_activate(d, &s->client);
  if (FAILED(hr) || FAILED(hr = IAudioClient_GetMixFormat(s->client, &mix))) {
    return hr;
  }
  s->sample = S_F32;
  s->channels = mix->nChannels;
  if (open_small(w, s, mix)) {
    CoTaskMemFree(mix);
    return S_OK;
  }
  const DWORD mask = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                         ? ((WAVEFORMATEXTENSIBLE *)(void *)mix)->dwChannelMask
                         : default_mask(mix->nChannels);
  const int convert = mix->nSamplesPerSec != rate || !is_f32(mix);
  CoTaskMemFree(mix);
  REFERENCE_TIME per = 0;
  if (FAILED(hr = daw_wasapi_activate(d, &s->client)) ||
      FAILED(hr = IAudioClient_GetDevicePeriod(s->client, &per, NULL))) {
    return hr;
  }
  s->period = frames_of(per, rate);
  s->period = s->period ? s->period : rate / 100;
  s->chunk = up_to(w->cfg.quantum, s->period);
  /* an input is read once a cycle: room for one that's late */
  const uint32_t ask = s->event ? s->chunk + s->period : 4 * s->chunk;
  const WAVEFORMATEXTENSIBLE f = format(rate, s->channels, mask, S_F32, 32);
  const DWORD flags = (s->event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0) |
                      (convert ? AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                     AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
                               : 0);
  hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, flags,
                               time_of(ask, rate), 0, &f.Format, NULL);
  if (FAILED(hr) ||
      FAILED(hr = IAudioClient_GetBufferSize(s->client, &s->buffer))) {
    return hr;
  }
  if (s->event && s->buffer < s->chunk + s->period) {
    if (s->buffer < 2 * s->period) {
      s->period = s->buffer / 2;
    }
    s->chunk = s->period;
  }
  return S_OK;
}

static HRESULT open_exclusive(const WASAPI *w, STREAM *s, IMMDevice *d) {
  static const struct {
    SAMPLE s;
    WORD valid;
  } TRY[] = {{S_F32, 32}, {S_I32, 32}, {S_I32, 24}, {S_I24, 24}, {S_I16, 16}};
  const uint32_t rate = w->cfg.rate;
  WAVEFORMATEX *mix = NULL;
  HRESULT hr = daw_wasapi_activate(d, &s->client);
  if (FAILED(hr) || FAILED(hr = IAudioClient_GetMixFormat(s->client, &mix))) {
    return hr;
  }
  /* stereo, else as many channels as the mixer gives it (an interface that
   * only takes all of its outputs at once) */
  const uint32_t channels[2] = {2, mix->nChannels};
  CoTaskMemFree(mix);
  WAVEFORMATEXTENSIBLE f;
  int found = 0;
  for (int c = 0; c < 2 && !found; c++) {
    for (size_t i = 0; i < sizeof TRY / sizeof TRY[0] && !found; i++) {
      f = format(rate, channels[c], default_mask(channels[c]), TRY[i].s,
                 TRY[i].valid);
      found =
          IAudioClient_IsFormatSupported(s->client, AUDCLNT_SHAREMODE_EXCLUSIVE,
                                         &f.Format, NULL) == S_OK;
      s->sample = TRY[i].s;
      s->channels = channels[c];
    }
  }
  if (!found) {
    return AUDCLNT_E_UNSUPPORTED_FORMAT;
  }
  REFERENCE_TIME min = 0, per = time_of(w->cfg.quantum, rate);
  if (FAILED(hr = IAudioClient_GetDevicePeriod(s->client, NULL, &min))) {
    return hr;
  }
  per = per < min ? min : per;
  hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_EXCLUSIVE,
                               AUDCLNT_STREAMFLAGS_EVENTCALLBACK, per, per,
                               &f.Format, NULL);
  if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
    /* the size it would take, asked for by a client anew */
    if (FAILED(hr = IAudioClient_GetBufferSize(s->client, &s->buffer)) ||
        FAILED(hr = daw_wasapi_activate(d, &s->client))) {
      return hr;
    }
    per = time_of(s->buffer, rate);
    hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_EXCLUSIVE,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK, per, per,
                                 &f.Format, NULL);
  }
  if (FAILED(hr) ||
      FAILED(hr = IAudioClient_GetBufferSize(s->client, &s->buffer))) {
    return hr;
  }
  s->exclusive = 1;
  s->period = s->chunk = s->buffer;
  return S_OK;
}

void daw_wasapi_close(STREAM *s) {
  if (!s) {
    return;
  }
  if (s->client) {
    IAudioClient_Stop(s->client);
  }
  if (s->render) {
    IAudioRenderClient_Release(s->render);
  }
  if (s->capture) {
    IAudioCaptureClient_Release(s->capture);
  }
  if (s->client) {
    IAudioClient_Release(s->client);
  }
  if (s->event) {
    CloseHandle(s->event);
  }
  free(s->ring);
  free(s);
}

static const char *why(HRESULT hr) {
  switch (hr) {
  case AUDCLNT_E_DEVICE_IN_USE:
    return "another program has it to itself";
  case AUDCLNT_E_UNSUPPORTED_FORMAT:
    return "no format of ours at the project's sample rate";
  case AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED:
    return "its settings don't allow exclusive use";
  case AUDCLNT_E_SERVICE_NOT_RUNNING:
    return "Windows' audio service isn't running";
  case E_OUTOFMEMORY:
    return "out of memory";
  default:
    return NULL;
  }
}

/* d opened, an output (started by the realtime thread) or an input
 * (running); NULL and the reason in err */
STREAM *daw_wasapi_open(WASAPI *w, IMMDevice *d, int output, char *err,
                        size_t errlen) {
  STREAM *s = calloc(1, sizeof *s);
  HRESULT hr = E_OUTOFMEMORY;
  if (!s) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  daw_wasapi_dev_id(d, s->id, sizeof s->id);
  daw_wasapi_dev_desc(d, s->desc, sizeof s->desc);
  if (output) {
    s->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (s->event) {
      hr = w->exclusive ? open_exclusive(w, s, d) : open_shared(w, s, d);
    }
    if (SUCCEEDED(hr)) {
      hr = IAudioClient_SetEventHandle(s->client, s->event);
    }
    if (SUCCEEDED(hr)) {
      hr = IAudioClient_GetService(s->client, &IID_IAudioRenderClient,
                                   (void **)&s->render);
    }
  } else {
    hr = open_shared(w, s, d);
    s->ring = SUCCEEDED(hr)
                  ? calloc((size_t)IN_RING * s->channels, sizeof *s->ring)
                  : NULL;
    if (SUCCEEDED(hr) && !s->ring) {
      hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr)) {
      hr = IAudioClient_GetService(s->client, &IID_IAudioCaptureClient,
                                   (void **)&s->capture);
    }
    if (SUCCEEDED(hr)) {
      hr = IAudioClient_Start(s->client);
    }
  }
  if (SUCCEEDED(hr) && (s->chunk == 0 || s->chunk > MAX_FRAMES)) {
    hr = AUDCLNT_E_BUFFER_SIZE_ERROR;
  }
  if (FAILED(hr)) {
    const char *said = why(hr);
    if (said) {
      snprintf(err, errlen, "%.60s: %s", s->desc, said);
    } else {
      snprintf(err, errlen, "%.60s: error 0x%08lx", s->desc, (unsigned long)hr);
    }
    daw_wasapi_close(s);
    return NULL;
  }
  REFERENCE_TIME l = 0;
  if (SUCCEEDED(IAudioClient_GetStreamLatency(s->client, &l))) {
    s->latency = frames_of(l, w->cfg.rate);
  }
  return s;
}
