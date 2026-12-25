#ifndef DAW_WASAPI_INTERNAL_H
#define DAW_WASAPI_INTERNAL_H

/* The WASAPI driver's files' shared state: wasapi_win.c the driver and its
 * control thread, wasapi_open_win.c the endpoints opened, wasapi_rt_win.c
 * the realtime thread. Only they include it: windows.h comes with it. */

#include "win_internal.h"

#include <stdatomic.h>

#define COBJMACROS
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <mmsystem.h>

#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

#define MAX_FRAMES 16384   /* a cycle's most */
#define IN_RING (1u << 16) /* an input's frames kept; a power of two */
#define LOOK_MS 1000       /* a lost device looked for again */

typedef enum { S_F32, S_I32, S_I24, S_I16 } SAMPLE;

/* an endpoint, open. The control thread's until published, then the
 * realtime one's until taken back */
typedef struct {
  char id[128], desc[96];
  IAudioClient *client;
  IAudioRenderClient *render;
  IAudioCaptureClient *capture;
  HANDLE event; /* the output's */
  int exclusive;
  SAMPLE sample;
  uint32_t channels;
  uint32_t period, chunk; /* the device's frames a wake; ours a cycle */
  uint32_t buffer;        /* the endpoint's, frames */
  uint32_t latency;       /* past its buffer, as it says (frames) */
  atomic_int lost;
  /* the realtime thread's */
  int started;
  int64_t woke;
  float *ring; /* an input's: IN_RING frames of its channels */
  uint64_t w, r;
  int primed;
} STREAM;

/* what's open: replaced whole, never changed */
typedef struct {
  STREAM *out;
  STREAM *in[DAW_DRIVER_INPUTS]; /* one a device */
  int n_in;
  struct {
    int in; /* -1: silent */
    uint32_t channel;
  } slot[DAW_DRIVER_INPUTS];
} SET;

typedef struct WASAPI {
  DAW_DRIVER_CONFIG cfg;
  int exclusive;
  DAW_WIN_MIDI *midi;
  pthread_t rt, control;
  int has_rt, has_control;
  atomic_int stop_rt, stop_control;
  HANDLE wake;  /* the realtime thread's: a set, or the end */
  HANDLE ack;   /* it took the set */
  HANDLE poke;  /* the control thread's */
  HANDLE ready; /* the control thread has been round once */
  _Atomic(SET *) next;
  atomic_int devices; /* endpoints came, went or moved */
  /* the control thread's */
  IMMDeviceEnumerator *devs;
  SET *set;
  /* under lock */
  pthread_mutex_t lock;
  DAW_DRIVER_PATCH patch[DAW_DRIVER_INPUTS];
  DAW_DRIVER_SOURCE src[DAW_DRIVER_SOURCES];
  size_t n_src;
  char state[96];
  char error[128]; /* why the output isn't open */
  uint32_t out_latency, in_latency[DAW_DRIVER_INPUTS];
  /* the realtime thread's */
  DAW_DRIVER_CYCLE cycle;
  int64_t ref; /* the cycles' time, the wakes' jitter smoothed */
  DAW_MIDI_EVENT midi_buf[DAW_DRIVER_MIDI];
  uint8_t sx_buf[2 * DAW_MIDI_SYSEX_MAX];
  DAW_DRIVER_MIDI_OUT mout[DAW_DRIVER_MIDI];
  uint32_t n_mout;
  float *buf;                       /* MAX_FRAMES of stereo */
  float *in_buf[DAW_DRIVER_INPUTS]; /* MAX_FRAMES each */
  /* published by it */
  atomic_uint quantum, xruns, load_bits;
  atomic_uint_fast64_t cycles;
} WASAPI;

/* wasapi_rt_win.c: the realtime thread (its argument the WASAPI), and a
 * sample's size */
void *daw_wasapi_run(void *data);
uint32_t daw_wasapi_sample_bytes(SAMPLE sample);

/* wasapi_open_win.c, the control thread's */
int daw_wasapi_dev_id(IMMDevice *device, char *out, size_t cap);
void daw_wasapi_dev_desc(IMMDevice *device, char *out, size_t cap);
/* a client of d's into *client, the one there let go of (a refused Initialize
 * leaves it spent) */
HRESULT daw_wasapi_activate(IMMDevice *device, IAudioClient **client);
/* `device` opened, an output (started by the realtime thread) or an input
 * (running); NULL and the reason in err */
STREAM *daw_wasapi_open(WASAPI *w, IMMDevice *device, int output, char *err,
                        size_t errlen);
void daw_wasapi_close(STREAM *stream);

#endif
