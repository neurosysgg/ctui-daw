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

static void utf8(const WCHAR *wchar, char *out, size_t cap) {
  out[0] = '\0';
  if (wchar &&
      !WideCharToMultiByte(CP_UTF8, 0, wchar, -1, out, (int)cap, NULL, NULL)) {
    out[cap - 1] = '\0';
  }
}

int daw_wasapi_dev_id(IMMDevice *device, char *out, size_t cap) {
  WCHAR *id = NULL;
  out[0] = '\0';

  if (SUCCEEDED(IMMDevice_GetId(device, &id))) {
    utf8(id, out, cap);
    CoTaskMemFree(id);
  }

  return out[0] != '\0';
}

void daw_wasapi_dev_desc(IMMDevice *device, char *out, size_t cap) {
  IPropertyStore *ps = NULL;
  out[0] = '\0';

  if (SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &ps))) {
    PROPVARIANT prop;
    PropVariantInit(&prop);

    if (SUCCEEDED(
            IPropertyStore_GetValue(ps, &PKEY_Device_FriendlyName, &prop)) &&
        prop.vt == VT_LPWSTR) {
      utf8(prop.pwszVal, out, cap);
    }

    PropVariantClear(&prop);
    IPropertyStore_Release(ps);
  }

  if (!out[0]) {
    snprintf(out, cap, "Audio device");
  }
}

HRESULT daw_wasapi_activate(IMMDevice *device, IAudioClient **client) {
  if (*client) {
    IAudioClient_Release(*client); /* a refused Initialize leaves it spent */
    *client = NULL;
  }

  return IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL,
                            (void **)client);
}

static WAVEFORMATEXTENSIBLE format(uint32_t rate, uint32_t channels, DWORD mask,
                                   SAMPLE sample, WORD valid) {
  WAVEFORMATEXTENSIBLE format = {0};
  const WORD bytes = (WORD)daw_wasapi_sample_bytes(sample);

  format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  format.Format.nChannels = (WORD)channels;
  format.Format.nSamplesPerSec = rate;
  format.Format.wBitsPerSample = (WORD)(8 * bytes);
  format.Format.nBlockAlign = (WORD)(channels * bytes);
  format.Format.nAvgBytesPerSec = rate * format.Format.nBlockAlign;
  format.Format.cbSize = sizeof format - sizeof format.Format;
  format.Samples.wValidBitsPerSample = valid;
  format.dwChannelMask = mask;
  format.SubFormat = sample == S_F32 ? SUB_FLOAT : SUB_PCM;

  return format;
}

static DWORD default_mask(uint32_t channels) {
  return channels == 1   ? SPEAKER_FRONT_CENTER
         : channels == 2 ? SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                         : 0;
}

static int is_f32(const WAVEFORMATEX *format) {
  return format->wBitsPerSample == 32 &&
         (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
          (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
           IsEqualGUID(&((const WAVEFORMATEXTENSIBLE *)format)->SubFormat,
                       &SUB_FLOAT)));
}

static uint32_t frames_of(REFERENCE_TIME duration, uint32_t rate) {
  return (uint32_t)((duration * rate + 5000000) / 10000000);
}

static REFERENCE_TIME time_of(uint32_t frames, uint32_t rate) {
  return ((REFERENCE_TIME)frames * 10000000 + rate / 2) / rate;
}

static uint32_t up_to(uint32_t value, uint32_t step) {
  return step ? (value + step - 1) / step * step : value;
}

/* IAudioClient3's small periods: 1 when the stream has one */
static int open_small(const WASAPI *w, STREAM *stream,
                      const WAVEFORMATEX *mix) {
  IAudioClient3 *c3 = NULL;
  UINT32 def;
  UINT32 step;
  UINT32 min;
  UINT32 max;
  UINT32 buffer = 0;

  if (mix->nSamplesPerSec != w->cfg.rate || !is_f32(mix) ||
      FAILED(IAudioClient_QueryInterface(stream->client, &IID_IAudioClient3,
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
             c3, stream->event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0, p, mix,
             NULL)) &&
         SUCCEEDED(IAudioClient_GetBufferSize(stream->client, &buffer)) &&
         buffer >= 2 * p;
    stream->period = stream->chunk = p;
    stream->buffer = buffer;
  }

  IAudioClient3_Release(c3);
  return ok;
}

static HRESULT open_shared(const WASAPI *w, STREAM *stream, IMMDevice *device) {
  const uint32_t rate = w->cfg.rate;
  WAVEFORMATEX *mix = NULL;
  HRESULT hr = daw_wasapi_activate(device, &stream->client);

  if (FAILED(hr) ||
      FAILED(hr = IAudioClient_GetMixFormat(stream->client, &mix))) {
    return hr;
  }

  stream->sample = S_F32;
  stream->channels = mix->nChannels;

  if (open_small(w, stream, mix)) {
    CoTaskMemFree(mix);
    return S_OK;
  }

  const DWORD mask = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                         ? ((WAVEFORMATEXTENSIBLE *)(void *)mix)->dwChannelMask
                         : default_mask(mix->nChannels);
  const int convert = mix->nSamplesPerSec != rate || !is_f32(mix);
  CoTaskMemFree(mix);
  REFERENCE_TIME per = 0;

  if (FAILED(hr = daw_wasapi_activate(device, &stream->client)) ||
      FAILED(hr = IAudioClient_GetDevicePeriod(stream->client, &per, NULL))) {
    return hr;
  }

  stream->period = frames_of(per, rate);
  stream->period = stream->period ? stream->period : rate / 100;
  stream->chunk = up_to(w->cfg.quantum, stream->period);
  /* an input is read once a cycle: room for one that's late */
  const uint32_t ask =
      stream->event ? stream->chunk + stream->period : 4 * stream->chunk;
  const WAVEFORMATEXTENSIBLE the_format =
      format(rate, stream->channels, mask, S_F32, 32);
  const DWORD flags = (stream->event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0) |
                      (convert ? AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                     AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
                               : 0);

  hr = IAudioClient_Initialize(stream->client, AUDCLNT_SHAREMODE_SHARED, flags,
                               time_of(ask, rate), 0, &the_format.Format, NULL);
  if (FAILED(hr) || FAILED(hr = IAudioClient_GetBufferSize(stream->client,
                                                           &stream->buffer))) {
    return hr;
  }

  if (stream->event && stream->buffer < stream->chunk + stream->period) {
    if (stream->buffer < 2 * stream->period) {
      stream->period = stream->buffer / 2;
    }

    stream->chunk = stream->period;
  }

  return S_OK;
}

static HRESULT open_exclusive(const WASAPI *w, STREAM *stream,
                              IMMDevice *device) {
  static const struct {
    SAMPLE s;
    WORD valid;
  } TRY[] = {{S_F32, 32}, {S_I32, 32}, {S_I32, 24}, {S_I24, 24}, {S_I16, 16}};
  const uint32_t rate = w->cfg.rate;
  WAVEFORMATEX *mix = NULL;
  HRESULT hr = daw_wasapi_activate(device, &stream->client);

  if (FAILED(hr) ||
      FAILED(hr = IAudioClient_GetMixFormat(stream->client, &mix))) {
    return hr;
  }

  /* stereo, else as many channels as the mixer gives it (an interface that
   * only takes all of its outputs at once) */
  const uint32_t channels[2] = {2, mix->nChannels};
  CoTaskMemFree(mix);
  WAVEFORMATEXTENSIBLE the_format;
  int found = 0;

  for (int c = 0; c < 2 && !found; c++) {
    for (size_t i = 0; i < sizeof TRY / sizeof TRY[0] && !found; i++) {
      the_format = format(rate, channels[c], default_mask(channels[c]),
                          TRY[i].s, TRY[i].valid);
      found = IAudioClient_IsFormatSupported(stream->client,
                                             AUDCLNT_SHAREMODE_EXCLUSIVE,
                                             &the_format.Format, NULL) == S_OK;
      stream->sample = TRY[i].s;
      stream->channels = channels[c];
    }
  }

  if (!found) {
    return AUDCLNT_E_UNSUPPORTED_FORMAT;
  }

  REFERENCE_TIME min = 0;
  REFERENCE_TIME per = time_of(w->cfg.quantum, rate);

  if (FAILED(hr = IAudioClient_GetDevicePeriod(stream->client, NULL, &min))) {
    return hr;
  }

  per = per < min ? min : per;
  hr = IAudioClient_Initialize(stream->client, AUDCLNT_SHAREMODE_EXCLUSIVE,
                               AUDCLNT_STREAMFLAGS_EVENTCALLBACK, per, per,
                               &the_format.Format, NULL);

  if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
    /* the size it would take, asked for by a client anew */
    if (FAILED(
            hr = IAudioClient_GetBufferSize(stream->client, &stream->buffer)) ||
        FAILED(hr = daw_wasapi_activate(device, &stream->client))) {
      return hr;
    }

    per = time_of(stream->buffer, rate);
    hr = IAudioClient_Initialize(stream->client, AUDCLNT_SHAREMODE_EXCLUSIVE,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK, per, per,
                                 &the_format.Format, NULL);
  }

  if (FAILED(hr) || FAILED(hr = IAudioClient_GetBufferSize(stream->client,
                                                           &stream->buffer))) {
    return hr;
  }

  stream->exclusive = 1;
  stream->period = stream->chunk = stream->buffer;
  return S_OK;
}

void daw_wasapi_close(STREAM *stream) {
  if (!stream) {
    return;
  }

  if (stream->client) {
    IAudioClient_Stop(stream->client);
  }

  if (stream->render) {
    IAudioRenderClient_Release(stream->render);
  }

  if (stream->capture) {
    IAudioCaptureClient_Release(stream->capture);
  }

  if (stream->client) {
    IAudioClient_Release(stream->client);
  }

  if (stream->event) {
    CloseHandle(stream->event);
  }

  free(stream->ring);
  free(stream);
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

/* `device` opened, an output (started by the realtime thread) or an input
 * (running); NULL and the reason in err */
STREAM *daw_wasapi_open(WASAPI *w, IMMDevice *device, int output, char *err,
                        size_t errlen) {
  STREAM *stream = calloc(1, sizeof *stream);
  HRESULT hr = E_OUTOFMEMORY;

  if (!stream) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  daw_wasapi_dev_id(device, stream->id, sizeof stream->id);
  daw_wasapi_dev_desc(device, stream->desc, sizeof stream->desc);

  if (output) {
    stream->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (stream->event) {
      hr = w->exclusive ? open_exclusive(w, stream, device)
                        : open_shared(w, stream, device);
    }

    if (SUCCEEDED(hr)) {
      hr = IAudioClient_SetEventHandle(stream->client, stream->event);
    }

    if (SUCCEEDED(hr)) {
      hr = IAudioClient_GetService(stream->client, &IID_IAudioRenderClient,
                                   (void **)&stream->render);
    }
  }

  else {
    hr = open_shared(w, stream, device);
    stream->ring = SUCCEEDED(hr) ? calloc((size_t)IN_RING * stream->channels,
                                          sizeof *stream->ring)
                                 : NULL;

    if (SUCCEEDED(hr) && !stream->ring) {
      hr = E_OUTOFMEMORY;
    }

    if (SUCCEEDED(hr)) {
      hr = IAudioClient_GetService(stream->client, &IID_IAudioCaptureClient,
                                   (void **)&stream->capture);
    }

    if (SUCCEEDED(hr)) {
      hr = IAudioClient_Start(stream->client);
    }
  }

  if (SUCCEEDED(hr) && (stream->chunk == 0 || stream->chunk > MAX_FRAMES)) {
    hr = AUDCLNT_E_BUFFER_SIZE_ERROR;
  }

  if (FAILED(hr)) {
    const char *said = why(hr);
    if (said) {
      snprintf(err, errlen, "%.60s: %s", stream->desc, said);
    }

    else {
      snprintf(err, errlen, "%.60s: error 0x%08lx", stream->desc,
               (unsigned long)hr);
    }

    daw_wasapi_close(stream);
    return NULL;
  }

  REFERENCE_TIME duration = 0;
  if (SUCCEEDED(IAudioClient_GetStreamLatency(stream->client, &duration))) {
    stream->latency = frames_of(duration, w->cfg.rate);
  }

  return stream;
}
