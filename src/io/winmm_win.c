/* MIDI on Windows through WinMM (win_internal.h), and the drivers' realtime
 * thread. */
#include "win_internal.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/ring.h"
#include "os/thread.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <avrt.h>
#include <mmsystem.h>

#define MAX_IN 32          /* inputs, by name, ever seen */
#define EVENT_RING 1024    /* an input's events between two takes */
#define SX_RING (1u << 18) /* SysEx bytes, a port's */
#define SX_BUFS 8          /* an input's SysEx buffers, and one's size */
#define SX_BUF 4096
#define OUT_RING 4096 /* a slot's messages waiting to be due */
#define SCAN_MS 1000  /* the ports looked at again */

int64_t daw_win_now(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

/* --- the realtime thread ------------------------------------------------- */

typedef struct {
  void *(*fn)(void *);
  void *arg;
} START;

static void *rt_run(void *data) {
  const START start = *(START *)data;
  free(data);
  DWORD task = 0;
  HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);

  if (!mm) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  }

  void *grown = start.fn(start.arg);
  if (mm) {
    AvRevertMmThreadCharacteristics(mm);
  }

  return grown;
}

int daw_win_thread(pthread_t *pthread, void *(*fn)(void *), void *arg) {
  START *start = malloc(sizeof *start);
  if (!start) {
    return -1;
  }

  *start = (START){fn, arg};
  const int rc = pthread_create(pthread, NULL, rt_run, start);

  if (rc != 0) {
    free(start);
  }

  return rc;
}

/* --- the ports' names ---------------------------------------------------- */

/* device i's name into out (UTF-8), 0 without one */
static int raw_name(int input, UINT i, char *out, size_t cap) {
  MIDIINCAPSW in;
  MIDIOUTCAPSW ou;
  const WCHAR *w = input ? in.szPname : ou.szPname;
  const MMRESULT result = input ? midiInGetDevCapsW(i, &in, sizeof in)
                                : midiOutGetDevCapsW(i, &ou, sizeof ou);

  return result == MMSYSERR_NOERROR &&
         WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 1;
}

/* the ports there are now, a name's second "NAME (2)"; ids, when not NULL,
 * each one's device number */
static size_t list(int input, DAW_DRIVER_PORT *out, UINT *ids, size_t max) {
  const UINT devs = input ? midiInGetNumDevs() : midiOutGetNumDevs();
  char names[2 * DAW_DRIVER_PORTS][96];
  size_t count = 0;

  for (UINT i = 0; i < devs && count < max && count < 2 * DAW_DRIVER_PORTS;
       i++) {
    if (!raw_name(input, i, names[count], sizeof names[count])) {
      continue;
    }

    int same = 1;
    for (size_t k = 0; k < count; k++) {
      same += strcmp(names[k], names[count]) == 0;
    }

    if (same > 1) {
      snprintf(out[count].name, sizeof out[count].name, "%.80s (%d)",
               names[count], same);
    }

    else {
      snprintf(out[count].name, sizeof out[count].name, "%s", names[count]);
    }

    snprintf(out[count].desc, sizeof out[count].desc, "%s", out[count].name);
    if (ids) {
      ids[count] = i;
    }

    count++;
  }

  return count;
}

size_t daw_win_midi_ports(DAW_DRIVER_PORT *out, size_t max) {
  return list(0, out, NULL, max);
}

size_t daw_win_midi_sources(DAW_DRIVER_PORT *out, size_t max) {
  return list(1, out, NULL, max);
}

/* --- in ------------------------------------------------------------------ */

typedef struct {
  DAW_MIDI_EVENT ev;
  int64_t t; /* when it came (daw_win_now) */
} TIMED;

/* an input by its name: made when it's first seen, kept until the end (the
 * realtime side may be reading its rings), its device opened and closed as
 * it comes and goes */
typedef struct {
  char name[96];
  HMIDIIN h;          /* NULL: not there, or another program's */
  HANDLE wake;        /* the keeper's */
  atomic_int slot;    /* 0, or the slot naming it */
  atomic_int closing; /* buffers coming back stay back */
  atomic_uint back;   /* the SysEx buffers to give it again, a bit each */
  MIDIHDR hdr[SX_BUFS];
  char data[SX_BUFS][SX_BUF];
  /* the callback's */
  DAW_MIDI_IN in;
  uint8_t sx[DAW_MIDI_SYSEX_MAX];
  DAW_RING ring, sx_ring;
} IN_DEV;

/* --- out ----------------------------------------------------------------- */

typedef struct {
  int64_t due;
  uint32_t sx_len; /* a SysEx's piece: its bytes in the sx ring */
  uint8_t len, b[3];
} OUT_MSG;

typedef struct {
  DAW_RING ring, sx_ring;
  HANDLE wake;
  pthread_t thread;
  atomic_int live; /* its thread runs: the realtime side may push */
  atomic_int stop;
  pthread_mutex_t lock; /* name */
  char name[96];
  atomic_uint serial; /* moved when name does */
  int cut;            /* the realtime side's: a SysEx that lost a piece */
  /* the thread's */
  HMIDIOUT h;
  uint32_t used;
  char buf[DAW_MIDI_SYSEX_MAX];
} OUT_SLOT;

struct DAW_WIN_MIDI {
  pthread_t keeper;
  int kept; /* the keeper runs */
  HANDLE wake;
  atomic_int stop;
  pthread_mutex_t lock; /* patch, open_names; the devices' slots */
  char patch[DAW_MIDI_IN_SLOTS][96];
  char open_names[512];
  IN_DEV *devs[MAX_IN];
  atomic_uint n_devs;
  OUT_SLOT *out[DAW_DRIVER_MIDI_OUTS];
};

/* --- in: WinMM's thread -------------------------------------------------- */

static void in_bytes(IN_DEV *in_dev, const uint8_t *bytes, size_t len,
                     int64_t tick) {
  /* a few bytes at a time: `events` holds what they make at most */
  for (size_t at = 0; at < len; at += 16) {
    DAW_MIDI_EVENT events[16];
    size_t used = 0;
    const size_t bytes_at = daw_midi_in_bytes(
        &in_dev->in, bytes + at, len - at < 16 ? len - at : 16, 0, events, 16,
        in_dev->sx, sizeof in_dev->sx, &used);

    for (size_t i = 0; i < bytes_at; i++) {
      if (daw_ring_space(&in_dev->ring) == 0) {
        return; /* full: dropped */
      }

      if (events[i].kind == DAW_MIDI_SYSEX) {
        if (daw_ring_space(&in_dev->sx_ring) < events[i].len) {
          continue;
        }

        for (uint32_t j = 0; j < events[i].len; j++) {
          daw_ring_push(&in_dev->sx_ring, &events[i].data[j]);
        }

        events[i].data = NULL;
      }

      daw_ring_push(&in_dev->ring, &(TIMED){events[i], tick});
    }
  }
}

/* a short message's bytes, by its status */
static size_t short_len(uint8_t status) {
  if (status >= 0xf0) {
    return status == 0xf2 ? 3 : status == 0xf1 || status == 0xf3 ? 2 : 1;
  }

  return (status & 0xe0) == 0xc0 ? 2 : 3; /* C0, D0 */
}

static void CALLBACK on_in(HMIDIIN h, UINT msg, DWORD_PTR user, DWORD_PTR p1,
                           DWORD_PTR p2) {
  (void)h;
  (void)p2; /* its own time, in ms: too coarse */
  IN_DEV *in_dev = (IN_DEV *)user;

  if (msg == MIM_DATA) {
    const uint8_t b[3] = {(uint8_t)p1, (uint8_t)(p1 >> 8), (uint8_t)(p1 >> 16)};
    if (b[0] >= 0x80) {
      in_bytes(in_dev, b, short_len(b[0]), daw_win_now());
    }
  }

  else if (msg == MIM_LONGDATA || msg == MIM_LONGERROR) {
    const MIDIHDR *hd = (const MIDIHDR *)p1;
    if (atomic_load(&in_dev->closing)) {
      return;
    }

    if (msg == MIM_LONGDATA) {
      in_bytes(in_dev, (const uint8_t *)hd->lpData, hd->dwBytesRecorded,
               daw_win_now());
    }

    /* given back by the keeper: not a call to make from here */
    atomic_fetch_or(&in_dev->back, 1u << (hd - in_dev->hdr));
    SetEvent(in_dev->wake);
  }
}

/* --- in: the keeper's thread --------------------------------------------- */

static void in_close(IN_DEV *in_dev) {
  if (!in_dev->h) {
    return;
  }

  atomic_store(&in_dev->closing, 1);
  midiInStop(in_dev->h);
  midiInReset(in_dev->h);

  for (int i = 0; i < SX_BUFS; i++) {
    midiInUnprepareHeader(in_dev->h, &in_dev->hdr[i], sizeof in_dev->hdr[i]);
  }

  midiInClose(in_dev->h);
  in_dev->h = NULL;
}

static void in_open(IN_DEV *in_dev, UINT id) {
  HMIDIIN h;
  in_dev->in.status = 0;
  in_dev->in.len = 0;
  in_dev->in.over = 0;
  atomic_store(&in_dev->back, 0);
  atomic_store(&in_dev->closing, 0);

  if (midiInOpen(&h, id, (DWORD_PTR)on_in, (DWORD_PTR)in_dev,
                 CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
    return; /* another program's: tried again at the next look */
  }

  in_dev->h = h;
  for (int i = 0; i < SX_BUFS; i++) {
    memset(&in_dev->hdr[i], 0, sizeof in_dev->hdr[i]);
    in_dev->hdr[i].lpData = in_dev->data[i];
    in_dev->hdr[i].dwBufferLength = SX_BUF;

    if (midiInPrepareHeader(h, &in_dev->hdr[i], sizeof in_dev->hdr[i]) ==
        MMSYSERR_NOERROR) {
      midiInAddBuffer(h, &in_dev->hdr[i], sizeof in_dev->hdr[i]);
    }
  }

  midiInStart(h);
}

static IN_DEV *in_new(const DAW_WIN_MIDI *midi, const char *name) {
  IN_DEV *in_dev = calloc(1, sizeof *in_dev);
  if (!in_dev || !daw_ring_init(&in_dev->ring, sizeof(TIMED), EVENT_RING)) {
    free(in_dev);
    return NULL;
  }

  if (!daw_ring_init(&in_dev->sx_ring, 1, SX_RING)) {
    daw_ring_fini(&in_dev->ring);
    free(in_dev);
    return NULL;
  }

  snprintf(in_dev->name, sizeof in_dev->name, "%s", name);
  in_dev->wake = midi->wake;
  return in_dev;
}

/* midi->lock held */
static int slot_for(const DAW_WIN_MIDI *midi, const char *name) {
  for (int k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    if (midi->patch[k][0] && strcmp(midi->patch[k], name) == 0) {
      return k + 1;
    }
  }

  return 0;
}

/* the inputs there are now opened, the ones gone closed */
static void in_scan(DAW_WIN_MIDI *midi) {
  DAW_DRIVER_PORT now[MAX_IN];
  UINT ids[MAX_IN];
  const size_t count = list(1, now, ids, MAX_IN);
  unsigned have = atomic_load(&midi->n_devs);

  for (unsigned i = 0; i < have; i++) {
    int there = 0;
    for (size_t k = 0; k < count; k++) {
      there |= strcmp(now[k].name, midi->devs[i]->name) == 0;
    }

    if (!there) {
      in_close(midi->devs[i]);
    }
  }

  for (size_t k = 0; k < count; k++) {
    IN_DEV *in_dev = NULL;
    for (unsigned i = 0; i < have && !in_dev; i++) {
      in_dev =
          strcmp(midi->devs[i]->name, now[k].name) == 0 ? midi->devs[i] : NULL;
    }

    if (!in_dev && have < MAX_IN && (in_dev = in_new(midi, now[k].name))) {
      pthread_mutex_lock(&midi->lock);
      atomic_store(&in_dev->slot, slot_for(midi, in_dev->name));
      midi->devs[have++] = in_dev;
      atomic_store_explicit(&midi->n_devs, have, memory_order_release);
      pthread_mutex_unlock(&midi->lock);
    }

    if (in_dev && !in_dev->h) {
      in_open(in_dev, ids[k]);
    }
  }

  char names[sizeof midi->open_names] = "";
  size_t at = 0;

  for (unsigned i = 0; i < have; i++) {
    if (midi->devs[i]->h && at < sizeof names) {
      const int w = snprintf(names + at, sizeof names - at, "%s%s",
                             at ? ", " : "", midi->devs[i]->name);
      at += w > 0 ? (size_t)w : 0;
    }
  }

  pthread_mutex_lock(&midi->lock);
  memcpy(midi->open_names, names, sizeof names);
  pthread_mutex_unlock(&midi->lock);
}

static void *keeper(void *data) {
  DAW_WIN_MIDI *midi = data;
  int64_t next = 0;

  while (!atomic_load(&midi->stop)) {
    const int64_t now = daw_win_now();
    if (now >= next) {
      in_scan(midi);
      next = daw_win_now() + (int64_t)SCAN_MS * 1000000;
    }

    for (unsigned i = 0; i < atomic_load(&midi->n_devs); i++) {
      IN_DEV *in_dev = midi->devs[i];
      const unsigned back = atomic_exchange(&in_dev->back, 0);

      for (int k = 0; in_dev->h && k < SX_BUFS; k++) {
        if (back >> k & 1) {
          midiInAddBuffer(in_dev->h, &in_dev->hdr[k], sizeof in_dev->hdr[k]);
        }
      }
    }

    WaitForSingleObject(midi->wake, SCAN_MS);
  }

  for (unsigned i = 0; i < atomic_load(&midi->n_devs); i++) {
    in_close(midi->devs[i]);
  }

  return NULL;
}

/* --- in: the realtime thread's ------------------------------------------- */

uint32_t daw_win_midi_take(DAW_WIN_MIDI *midi, DAW_MIDI_EVENT *out,
                           uint32_t max, uint8_t *sysex, size_t cap,
                           int64_t ref, uint32_t frames, uint32_t rate) {
  const unsigned devs =
      atomic_load_explicit(&midi->n_devs, memory_order_acquire);
  const int64_t from = ref - (int64_t)frames * 1000000000 / rate;
  uint32_t count = 0;
  size_t used = 0;

  for (unsigned i = 0; i < devs; i++) {
    IN_DEV *in_dev = midi->devs[i];
    const int slot = atomic_load(&in_dev->slot);
    const TIMED *timed;

    while (count < max && (timed = daw_ring_peek(&in_dev->ring))) {
      DAW_MIDI_EVENT event = timed->ev;
      if (event.kind == DAW_MIDI_SYSEX && used + event.len > cap) {
        break; /* the next cycle's */
      }

      const int64_t frame =
          timed->t > from ? (timed->t - from) * rate / 1000000000 : 0;
      event.offset = frame < frames ? (uint32_t)frame : frames - 1;
      event.port = (uint8_t)slot;
      daw_ring_pop(&in_dev->ring);

      if (event.kind == DAW_MIDI_SYSEX) {
        for (uint32_t j = 0; j < event.len; j++) {
          sysex[used + j] = *(const uint8_t *)daw_ring_peek(&in_dev->sx_ring);
          daw_ring_pop(&in_dev->sx_ring);
        }

        event.data = sysex + used;
        used += event.len;
      }

      /* the inputs' together by time; one's own stay in their order */
      uint32_t at = count++;
      while (at > 0 && out[at - 1].offset > event.offset) {
        out[at] = out[at - 1];
        at--;
      }

      out[at] = event;
    }
  }

  return count;
}

/* --- out: a slot's thread ------------------------------------------------ */

static void out_close(OUT_SLOT *out_slot) {
  if (out_slot->h) {
    midiOutClose(out_slot->h);
    out_slot->h = NULL;
  }
}

static void out_open(OUT_SLOT *out_slot, const char *name) {
  DAW_DRIVER_PORT now[DAW_DRIVER_PORTS];
  UINT ids[DAW_DRIVER_PORTS];
  const size_t count = list(0, now, ids, DAW_DRIVER_PORTS);

  for (size_t i = 0; i < count; i++) {
    if (strcmp(now[i].name, name) == 0) {
      if (midiOutOpen(&out_slot->h, ids[i], 0, 0, CALLBACK_NULL) !=
          MMSYSERR_NOERROR) {
        out_slot->h = NULL;
      }

      return;
    }
  }
}

/* buf's SysEx, whole; until the driver's done with it (a cable's pace is
 * 0.32 ms a byte: given three times that and a second) */
static void out_long(OUT_SLOT *out_slot) {
  MIDIHDR hd = {0};
  hd.lpData = out_slot->buf;
  hd.dwBufferLength = out_slot->used;
  hd.dwBytesRecorded = out_slot->used;

  if (midiOutPrepareHeader(out_slot->h, &hd, sizeof hd) != MMSYSERR_NOERROR) {
    return;
  }

  if (midiOutLongMsg(out_slot->h, &hd, sizeof hd) == MMSYSERR_NOERROR) {
    const volatile DWORD *flags = &hd.dwFlags;
    const int64_t end =
        daw_win_now() + 1000000000 + (int64_t)out_slot->used * 1000000;

    while (!(*flags & MHDR_DONE)) {
      if (atomic_load(&out_slot->stop) || daw_win_now() > end) {
        midiOutReset(out_slot->h); /* gives it back */
        break;
      }

      Sleep(1);
    }
  }

  /* hd is this frame's: never left with the driver */
  while (midiOutUnprepareHeader(out_slot->h, &hd, sizeof hd) ==
         MIDIERR_STILLPLAYING) {
    Sleep(1);
  }
}

static void out_send(OUT_SLOT *out_slot, const OUT_MSG *msg) {
  if (msg->len) {
    if (out_slot->h &&
        midiOutShortMsg(out_slot->h, (DWORD)msg->b[0] | (DWORD)msg->b[1] << 8 |
                                         (DWORD)msg->b[2] << 16) ==
            MMSYSERR_NODRIVER) {
      out_close(out_slot); /* unplugged: looked for again */
    }

    return;
  }

  for (uint32_t i = 0; i < msg->sx_len; i++) {
    const uint8_t b = *(const uint8_t *)daw_ring_peek(&out_slot->sx_ring);
    daw_ring_pop(&out_slot->sx_ring);

    if (b == 0xf0) {
      out_slot->used = 0;
    }

    if (out_slot->used < sizeof out_slot->buf) {
      out_slot->buf[out_slot->used++] = (char)b;
    }

    if (b == 0xf7) {
      if (out_slot->h &&
          daw_midi_sysex_ok((const uint8_t *)out_slot->buf, out_slot->used)) {
        out_long(out_slot);
      }

      out_slot->used = 0;
    }
  }
}

static void *out_run(void *data) {
  OUT_SLOT *out_slot = data;
  unsigned serial = 0;
  char name[sizeof out_slot->name] = "";
  int64_t look = 0; /* when the port was last looked for */

  while (!atomic_load(&out_slot->stop)) {
    const unsigned s = atomic_load(&out_slot->serial);
    if (s != serial) {
      serial = s;
      pthread_mutex_lock(&out_slot->lock);
      memcpy(name, out_slot->name, sizeof name);
      pthread_mutex_unlock(&out_slot->lock);
      out_close(out_slot);
      look = 0;
    }

    if (name[0] && !out_slot->h &&
        (!look || daw_win_now() - look > (int64_t)SCAN_MS * 1000000)) {
      out_open(out_slot, name);
      look = daw_win_now();
    }

    const OUT_MSG *msg = daw_ring_peek(&out_slot->ring);
    if (!msg) {
      WaitForSingleObject(out_slot->wake,
                          name[0] && !out_slot->h ? SCAN_MS : INFINITE);
      continue;
    }

    daw_os_sleep_until(msg->due);
    out_send(out_slot, msg);
    daw_ring_pop(&out_slot->ring);
  }

  out_close(out_slot);
  return NULL;
}

static void out_free(OUT_SLOT *out_slot) {
  if (!out_slot) {
    return;
  }

  if (atomic_load(&out_slot->live)) {
    atomic_store(&out_slot->stop, 1);
    SetEvent(out_slot->wake);
    pthread_join(out_slot->thread, NULL);
  }

  if (out_slot->wake) {
    CloseHandle(out_slot->wake);
  }

  daw_ring_fini(&out_slot->ring);
  daw_ring_fini(&out_slot->sx_ring);
  pthread_mutex_destroy(&out_slot->lock);
  free(out_slot);
}

/* --- out: the realtime thread's ------------------------------------------ */

void daw_win_midi_send(DAW_WIN_MIDI *midi, const DAW_DRIVER_MIDI_OUT *midi_out,
                       uint32_t count, int64_t ref, uint32_t rate) {
  unsigned told = 0;
  for (uint32_t i = 0; i < count; i++) {
    const DAW_DRIVER_MIDI_OUT *other_midi_out = &midi_out[i];
    OUT_SLOT *out_slot = other_midi_out->slot < DAW_DRIVER_MIDI_OUTS
                             ? midi->out[other_midi_out->slot]
                             : NULL;

    if (!out_slot ||
        !atomic_load_explicit(&out_slot->live, memory_order_acquire)) {
      continue;
    }

    OUT_MSG q = {ref + (int64_t)other_midi_out->offset * 1000000000 / rate,
                 0,
                 other_midi_out->len,
                 {0}};
    memcpy(q.b, other_midi_out->b, sizeof q.b);

    if (other_midi_out->len == 0) {
      if (!other_midi_out->sx || !other_midi_out->sx_len) {
        continue;
      }

      /* a message that lost a piece isn't sent on without it */
      out_slot->cut = out_slot->cut && other_midi_out->sx[0] != 0xf0;
      if (out_slot->cut || daw_ring_space(&out_slot->ring) == 0 ||
          daw_ring_space(&out_slot->sx_ring) < other_midi_out->sx_len) {
        out_slot->cut = 1;
        continue;
      }

      for (uint32_t j = 0; j < other_midi_out->sx_len; j++) {
        daw_ring_push(&out_slot->sx_ring, &other_midi_out->sx[j]);
      }

      q.sx_len = other_midi_out->sx_len;
    }

    else if (other_midi_out->len > 3) {
      continue;
    }

    daw_ring_push(&out_slot->ring, &q); /* full: dropped */
    told |= 1u << other_midi_out->slot;
  }

  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    if (told >> k & 1) {
      SetEvent(midi->out[k]->wake);
    }
  }
}

/* --- the calls ------------------------------------------------------------ */

DAW_WIN_MIDI *daw_win_midi_new(int in) {
  DAW_WIN_MIDI *midi = calloc(1, sizeof *midi);
  if (!midi) {
    return NULL;
  }

  pthread_mutex_init(&midi->lock, NULL);
  /* every slot's struct from the start, so the realtime side finds it by
   * its index; its thread and rings when it's first used */
  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    midi->out[k] = calloc(1, sizeof *midi->out[k]);
    if (!midi->out[k]) {
      daw_win_midi_free(midi);
      return NULL;
    }

    pthread_mutex_init(&midi->out[k]->lock, NULL);
  }

  midi->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
  /* WinMM loaded before a second thread asks it: wine's answers 0 ports to
   * whoever comes while another's first call is loading it */
  midiInGetNumDevs();
  midiOutGetNumDevs();
  midi->kept = in && midi->wake &&
               pthread_create(&midi->keeper, NULL, keeper, midi) == 0;

  return midi;
}

void daw_win_midi_free(DAW_WIN_MIDI *midi) {
  if (!midi) {
    return;
  }

  if (midi->kept) {
    atomic_store(&midi->stop, 1);
    SetEvent(midi->wake);
    pthread_join(midi->keeper, NULL);
  }

  for (unsigned i = 0; i < atomic_load(&midi->n_devs); i++) {
    daw_ring_fini(&midi->devs[i]->ring);
    daw_ring_fini(&midi->devs[i]->sx_ring);
    free(midi->devs[i]);
  }

  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    out_free(midi->out[k]);
  }

  if (midi->wake) {
    CloseHandle(midi->wake);
  }

  pthread_mutex_destroy(&midi->lock);
  free(midi);
}

/* the slot's rings and thread, once */
static int out_start(OUT_SLOT *out_slot) {
  if (atomic_load(&out_slot->live)) {
    return 1;
  }

  if ((!out_slot->ring.slots &&
       !daw_ring_init(&out_slot->ring, sizeof(OUT_MSG), OUT_RING)) ||
      (!out_slot->sx_ring.slots &&
       !daw_ring_init(&out_slot->sx_ring, 1, SX_RING))) {
    return 0;
  }

  out_slot->wake =
      out_slot->wake ? out_slot->wake : CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!out_slot->wake ||
      daw_win_thread(&out_slot->thread, out_run, out_slot) != 0) {
    return 0;
  }

  atomic_store_explicit(&out_slot->live, 1, memory_order_release);
  return 1;
}

void daw_win_midi_patch(DAW_WIN_MIDI *midi, const char *const *names,
                        size_t count) {
  for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    OUT_SLOT *out_slot = midi->out[k];
    const char *want = k < count && names[k] ? names[k] : "";

    if (strcmp(out_slot->name, want) == 0 || !out_start(out_slot)) {
      continue; /* this side alone writes the name */
    }

    pthread_mutex_lock(&out_slot->lock);
    snprintf(out_slot->name, sizeof out_slot->name, "%s", want);
    pthread_mutex_unlock(&out_slot->lock);
    atomic_fetch_add(&out_slot->serial, 1);
    SetEvent(out_slot->wake);
  }
}

void daw_win_midi_in_patch(DAW_WIN_MIDI *midi, const char *const *names,
                           size_t count) {
  pthread_mutex_lock(&midi->lock);
  for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    snprintf(midi->patch[k], sizeof midi->patch[k], "%s",
             k < count && names[k] ? names[k] : "");
  }

  for (unsigned i = 0; i < atomic_load(&midi->n_devs); i++) {
    atomic_store(&midi->devs[i]->slot, slot_for(midi, midi->devs[i]->name));
  }

  pthread_mutex_unlock(&midi->lock);
}

void daw_win_midi_inputs(DAW_WIN_MIDI *midi, char *buf, size_t len) {
  pthread_mutex_lock(&midi->lock);
  snprintf(buf, len, "%s", midi->open_names);
  pthread_mutex_unlock(&midi->lock);
}
