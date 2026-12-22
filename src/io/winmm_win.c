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
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* --- the realtime thread ------------------------------------------------- */

typedef struct {
  void *(*fn)(void *);
  void *arg;
} START;

static void *rt_run(void *v) {
  const START s = *(START *)v;
  free(v);
  DWORD task = 0;
  HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (!mm) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  }
  void *r = s.fn(s.arg);
  if (mm) {
    AvRevertMmThreadCharacteristics(mm);
  }
  return r;
}

int daw_win_thread(pthread_t *t, void *(*fn)(void *), void *arg) {
  START *s = malloc(sizeof *s);
  if (!s) {
    return -1;
  }
  *s = (START){fn, arg};
  const int r = pthread_create(t, NULL, rt_run, s);
  if (r != 0) {
    free(s);
  }
  return r;
}

/* --- the ports' names ---------------------------------------------------- */

/* device i's name into out (UTF-8), 0 without one */
static int raw_name(int input, UINT i, char *out, size_t cap) {
  MIDIINCAPSW in;
  MIDIOUTCAPSW ou;
  const WCHAR *w = input ? in.szPname : ou.szPname;
  const MMRESULT r = input ? midiInGetDevCapsW(i, &in, sizeof in)
                           : midiOutGetDevCapsW(i, &ou, sizeof ou);
  return r == MMSYSERR_NOERROR &&
         WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 1;
}

/* the ports there are now, a name's second "NAME (2)"; ids, when not NULL,
 * each one's device number */
static size_t list(int input, DAW_DRIVER_PORT *out, UINT *ids, size_t max) {
  const UINT devs = input ? midiInGetNumDevs() : midiOutGetNumDevs();
  char names[2 * DAW_DRIVER_PORTS][96];
  size_t n = 0;
  for (UINT i = 0; i < devs && n < max && n < 2 * DAW_DRIVER_PORTS; i++) {
    if (!raw_name(input, i, names[n], sizeof names[n])) {
      continue;
    }
    int same = 1;
    for (size_t k = 0; k < n; k++) {
      same += strcmp(names[k], names[n]) == 0;
    }
    if (same > 1) {
      snprintf(out[n].name, sizeof out[n].name, "%.80s (%d)", names[n], same);
    } else {
      snprintf(out[n].name, sizeof out[n].name, "%s", names[n]);
    }
    snprintf(out[n].desc, sizeof out[n].desc, "%s", out[n].name);
    if (ids) {
      ids[n] = i;
    }
    n++;
  }
  return n;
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

static void in_bytes(IN_DEV *d, const uint8_t *b, size_t n, int64_t t) {
  /* a few bytes at a time: ev holds what they make at most */
  for (size_t at = 0; at < n; at += 16) {
    DAW_MIDI_EVENT ev[16];
    size_t used = 0;
    const size_t k =
        daw_midi_in_bytes(&d->in, b + at, n - at < 16 ? n - at : 16, 0, ev, 16,
                          d->sx, sizeof d->sx, &used);
    for (size_t i = 0; i < k; i++) {
      if (daw_ring_space(&d->ring) == 0) {
        return; /* full: dropped */
      }
      if (ev[i].kind == DAW_MIDI_SYSEX) {
        if (daw_ring_space(&d->sx_ring) < ev[i].len) {
          continue;
        }
        for (uint32_t j = 0; j < ev[i].len; j++) {
          daw_ring_push(&d->sx_ring, &ev[i].data[j]);
        }
        ev[i].data = NULL;
      }
      daw_ring_push(&d->ring, &(TIMED){ev[i], t});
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
  IN_DEV *d = (IN_DEV *)user;
  if (msg == MIM_DATA) {
    const uint8_t b[3] = {(uint8_t)p1, (uint8_t)(p1 >> 8), (uint8_t)(p1 >> 16)};
    if (b[0] >= 0x80) {
      in_bytes(d, b, short_len(b[0]), daw_win_now());
    }
  } else if (msg == MIM_LONGDATA || msg == MIM_LONGERROR) {
    const MIDIHDR *hd = (const MIDIHDR *)p1;
    if (atomic_load(&d->closing)) {
      return;
    }
    if (msg == MIM_LONGDATA) {
      in_bytes(d, (const uint8_t *)hd->lpData, hd->dwBytesRecorded,
               daw_win_now());
    }
    /* given back by the keeper: not a call to make from here */
    atomic_fetch_or(&d->back, 1u << (hd - d->hdr));
    SetEvent(d->wake);
  }
}

/* --- in: the keeper's thread --------------------------------------------- */

static void in_close(IN_DEV *d) {
  if (!d->h) {
    return;
  }
  atomic_store(&d->closing, 1);
  midiInStop(d->h);
  midiInReset(d->h);
  for (int i = 0; i < SX_BUFS; i++) {
    midiInUnprepareHeader(d->h, &d->hdr[i], sizeof d->hdr[i]);
  }
  midiInClose(d->h);
  d->h = NULL;
}

static void in_open(IN_DEV *d, UINT id) {
  HMIDIIN h;
  d->in.status = 0;
  d->in.len = 0;
  d->in.over = 0;
  atomic_store(&d->back, 0);
  atomic_store(&d->closing, 0);
  if (midiInOpen(&h, id, (DWORD_PTR)on_in, (DWORD_PTR)d, CALLBACK_FUNCTION) !=
      MMSYSERR_NOERROR) {
    return; /* another program's: tried again at the next look */
  }
  d->h = h;
  for (int i = 0; i < SX_BUFS; i++) {
    memset(&d->hdr[i], 0, sizeof d->hdr[i]);
    d->hdr[i].lpData = d->data[i];
    d->hdr[i].dwBufferLength = SX_BUF;
    if (midiInPrepareHeader(h, &d->hdr[i], sizeof d->hdr[i]) ==
        MMSYSERR_NOERROR) {
      midiInAddBuffer(h, &d->hdr[i], sizeof d->hdr[i]);
    }
  }
  midiInStart(h);
}

static IN_DEV *in_new(const DAW_WIN_MIDI *m, const char *name) {
  IN_DEV *d = calloc(1, sizeof *d);
  if (!d || !daw_ring_init(&d->ring, sizeof(TIMED), EVENT_RING)) {
    free(d);
    return NULL;
  }
  if (!daw_ring_init(&d->sx_ring, 1, SX_RING)) {
    daw_ring_fini(&d->ring);
    free(d);
    return NULL;
  }
  snprintf(d->name, sizeof d->name, "%s", name);
  d->wake = m->wake;
  return d;
}

/* m->lock held */
static int slot_for(const DAW_WIN_MIDI *m, const char *name) {
  for (int k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    if (m->patch[k][0] && strcmp(m->patch[k], name) == 0) {
      return k + 1;
    }
  }
  return 0;
}

/* the inputs there are now opened, the ones gone closed */
static void in_scan(DAW_WIN_MIDI *m) {
  DAW_DRIVER_PORT now[MAX_IN];
  UINT ids[MAX_IN];
  const size_t n = list(1, now, ids, MAX_IN);
  unsigned have = atomic_load(&m->n_devs);
  for (unsigned i = 0; i < have; i++) {
    int there = 0;
    for (size_t k = 0; k < n; k++) {
      there |= strcmp(now[k].name, m->devs[i]->name) == 0;
    }
    if (!there) {
      in_close(m->devs[i]);
    }
  }
  for (size_t k = 0; k < n; k++) {
    IN_DEV *d = NULL;
    for (unsigned i = 0; i < have && !d; i++) {
      d = strcmp(m->devs[i]->name, now[k].name) == 0 ? m->devs[i] : NULL;
    }
    if (!d && have < MAX_IN && (d = in_new(m, now[k].name))) {
      pthread_mutex_lock(&m->lock);
      atomic_store(&d->slot, slot_for(m, d->name));
      m->devs[have++] = d;
      atomic_store_explicit(&m->n_devs, have, memory_order_release);
      pthread_mutex_unlock(&m->lock);
    }
    if (d && !d->h) {
      in_open(d, ids[k]);
    }
  }
  char names[sizeof m->open_names] = "";
  size_t at = 0;
  for (unsigned i = 0; i < have; i++) {
    if (m->devs[i]->h && at < sizeof names) {
      const int w = snprintf(names + at, sizeof names - at, "%s%s",
                             at ? ", " : "", m->devs[i]->name);
      at += w > 0 ? (size_t)w : 0;
    }
  }
  pthread_mutex_lock(&m->lock);
  memcpy(m->open_names, names, sizeof names);
  pthread_mutex_unlock(&m->lock);
}

static void *keeper(void *v) {
  DAW_WIN_MIDI *m = v;
  int64_t next = 0;
  while (!atomic_load(&m->stop)) {
    const int64_t now = daw_win_now();
    if (now >= next) {
      in_scan(m);
      next = daw_win_now() + (int64_t)SCAN_MS * 1000000;
    }
    for (unsigned i = 0; i < atomic_load(&m->n_devs); i++) {
      IN_DEV *d = m->devs[i];
      const unsigned back = atomic_exchange(&d->back, 0);
      for (int k = 0; d->h && k < SX_BUFS; k++) {
        if (back >> k & 1) {
          midiInAddBuffer(d->h, &d->hdr[k], sizeof d->hdr[k]);
        }
      }
    }
    WaitForSingleObject(m->wake, SCAN_MS);
  }
  for (unsigned i = 0; i < atomic_load(&m->n_devs); i++) {
    in_close(m->devs[i]);
  }
  return NULL;
}

/* --- in: the realtime thread's ------------------------------------------- */

uint32_t daw_win_midi_take(DAW_WIN_MIDI *m, DAW_MIDI_EVENT *out, uint32_t max,
                           uint8_t *sx, size_t cap, int64_t ref,
                           uint32_t frames, uint32_t rate) {
  const unsigned devs = atomic_load_explicit(&m->n_devs, memory_order_acquire);
  const int64_t from = ref - (int64_t)frames * 1000000000 / rate;
  uint32_t n = 0;
  size_t used = 0;
  for (unsigned i = 0; i < devs; i++) {
    IN_DEV *d = m->devs[i];
    const int slot = atomic_load(&d->slot);
    const TIMED *e;
    while (n < max && (e = daw_ring_peek(&d->ring))) {
      DAW_MIDI_EVENT ev = e->ev;
      if (ev.kind == DAW_MIDI_SYSEX && used + ev.len > cap) {
        break; /* the next cycle's */
      }
      const int64_t f = e->t > from ? (e->t - from) * rate / 1000000000 : 0;
      ev.offset = f < frames ? (uint32_t)f : frames - 1;
      ev.port = (uint8_t)slot;
      daw_ring_pop(&d->ring);
      if (ev.kind == DAW_MIDI_SYSEX) {
        for (uint32_t j = 0; j < ev.len; j++) {
          sx[used + j] = *(const uint8_t *)daw_ring_peek(&d->sx_ring);
          daw_ring_pop(&d->sx_ring);
        }
        ev.data = sx + used;
        used += ev.len;
      }
      /* the inputs' together by time; one's own stay in their order */
      uint32_t at = n++;
      while (at > 0 && out[at - 1].offset > ev.offset) {
        out[at] = out[at - 1];
        at--;
      }
      out[at] = ev;
    }
  }
  return n;
}

/* --- out: a slot's thread ------------------------------------------------ */

static void out_close(OUT_SLOT *o) {
  if (o->h) {
    midiOutClose(o->h);
    o->h = NULL;
  }
}

static void out_open(OUT_SLOT *o, const char *name) {
  DAW_DRIVER_PORT now[DAW_DRIVER_PORTS];
  UINT ids[DAW_DRIVER_PORTS];
  const size_t n = list(0, now, ids, DAW_DRIVER_PORTS);
  for (size_t i = 0; i < n; i++) {
    if (strcmp(now[i].name, name) == 0) {
      if (midiOutOpen(&o->h, ids[i], 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        o->h = NULL;
      }
      return;
    }
  }
}

/* buf's SysEx, whole; until the driver's done with it (a cable's pace is
 * 0.32 ms a byte: given three times that and a second) */
static void out_long(OUT_SLOT *o) {
  MIDIHDR hd = {0};
  hd.lpData = o->buf;
  hd.dwBufferLength = o->used;
  hd.dwBytesRecorded = o->used;
  if (midiOutPrepareHeader(o->h, &hd, sizeof hd) != MMSYSERR_NOERROR) {
    return;
  }
  if (midiOutLongMsg(o->h, &hd, sizeof hd) == MMSYSERR_NOERROR) {
    const volatile DWORD *flags = &hd.dwFlags;
    const int64_t end = daw_win_now() + 1000000000 + (int64_t)o->used * 1000000;
    while (!(*flags & MHDR_DONE)) {
      if (atomic_load(&o->stop) || daw_win_now() > end) {
        midiOutReset(o->h); /* gives it back */
        break;
      }
      Sleep(1);
    }
  }
  /* hd is this frame's: never left with the driver */
  while (midiOutUnprepareHeader(o->h, &hd, sizeof hd) == MIDIERR_STILLPLAYING) {
    Sleep(1);
  }
}

static void out_send(OUT_SLOT *o, const OUT_MSG *m) {
  if (m->len) {
    if (o->h &&
        midiOutShortMsg(o->h, (DWORD)m->b[0] | (DWORD)m->b[1] << 8 |
                                  (DWORD)m->b[2] << 16) == MMSYSERR_NODRIVER) {
      out_close(o); /* unplugged: looked for again */
    }
    return;
  }
  for (uint32_t i = 0; i < m->sx_len; i++) {
    const uint8_t b = *(const uint8_t *)daw_ring_peek(&o->sx_ring);
    daw_ring_pop(&o->sx_ring);
    if (b == 0xf0) {
      o->used = 0;
    }
    if (o->used < sizeof o->buf) {
      o->buf[o->used++] = (char)b;
    }
    if (b == 0xf7) {
      if (o->h && daw_midi_sysex_ok((const uint8_t *)o->buf, o->used)) {
        out_long(o);
      }
      o->used = 0;
    }
  }
}

static void *out_run(void *v) {
  OUT_SLOT *o = v;
  unsigned serial = 0;
  char name[sizeof o->name] = "";
  int64_t look = 0; /* when the port was last looked for */
  while (!atomic_load(&o->stop)) {
    const unsigned s = atomic_load(&o->serial);
    if (s != serial) {
      serial = s;
      pthread_mutex_lock(&o->lock);
      memcpy(name, o->name, sizeof name);
      pthread_mutex_unlock(&o->lock);
      out_close(o);
      look = 0;
    }
    if (name[0] && !o->h &&
        (!look || daw_win_now() - look > (int64_t)SCAN_MS * 1000000)) {
      out_open(o, name);
      look = daw_win_now();
    }
    const OUT_MSG *m = daw_ring_peek(&o->ring);
    if (!m) {
      WaitForSingleObject(o->wake, name[0] && !o->h ? SCAN_MS : INFINITE);
      continue;
    }
    daw_os_sleep_until(m->due);
    out_send(o, m);
    daw_ring_pop(&o->ring);
  }
  out_close(o);
  return NULL;
}

static void out_free(OUT_SLOT *o) {
  if (!o) {
    return;
  }
  if (atomic_load(&o->live)) {
    atomic_store(&o->stop, 1);
    SetEvent(o->wake);
    pthread_join(o->thread, NULL);
  }
  if (o->wake) {
    CloseHandle(o->wake);
  }
  daw_ring_fini(&o->ring);
  daw_ring_fini(&o->sx_ring);
  pthread_mutex_destroy(&o->lock);
  free(o);
}

/* --- out: the realtime thread's ------------------------------------------ */

void daw_win_midi_send(DAW_WIN_MIDI *m, const DAW_DRIVER_MIDI_OUT *out,
                       uint32_t n, int64_t ref, uint32_t rate) {
  unsigned told = 0;
  for (uint32_t i = 0; i < n; i++) {
    const DAW_DRIVER_MIDI_OUT *e = &out[i];
    OUT_SLOT *o = e->slot < DAW_DRIVER_MIDI_OUTS ? m->out[e->slot] : NULL;
    if (!o || !atomic_load_explicit(&o->live, memory_order_acquire)) {
      continue;
    }
    OUT_MSG q = {ref + (int64_t)e->offset * 1000000000 / rate, 0, e->len, {0}};
    memcpy(q.b, e->b, sizeof q.b);
    if (e->len == 0) {
      if (!e->sx || !e->sx_len) {
        continue;
      }
      /* a message that lost a piece isn't sent on without it */
      o->cut = o->cut && e->sx[0] != 0xf0;
      if (o->cut || daw_ring_space(&o->ring) == 0 ||
          daw_ring_space(&o->sx_ring) < e->sx_len) {
        o->cut = 1;
        continue;
      }
      for (uint32_t j = 0; j < e->sx_len; j++) {
        daw_ring_push(&o->sx_ring, &e->sx[j]);
      }
      q.sx_len = e->sx_len;
    } else if (e->len > 3) {
      continue;
    }
    daw_ring_push(&o->ring, &q); /* full: dropped */
    told |= 1u << e->slot;
  }
  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    if (told >> k & 1) {
      SetEvent(m->out[k]->wake);
    }
  }
}

/* --- the calls ------------------------------------------------------------ */

DAW_WIN_MIDI *daw_win_midi_new(int in) {
  DAW_WIN_MIDI *m = calloc(1, sizeof *m);
  if (!m) {
    return NULL;
  }
  pthread_mutex_init(&m->lock, NULL);
  /* every slot's struct from the start, so the realtime side finds it by
   * its index; its thread and rings when it's first used */
  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    m->out[k] = calloc(1, sizeof *m->out[k]);
    if (!m->out[k]) {
      daw_win_midi_free(m);
      return NULL;
    }
    pthread_mutex_init(&m->out[k]->lock, NULL);
  }
  m->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
  /* WinMM loaded before a second thread asks it: wine's answers 0 ports to
   * whoever comes while another's first call is loading it */
  midiInGetNumDevs();
  midiOutGetNumDevs();
  m->kept = in && m->wake && pthread_create(&m->keeper, NULL, keeper, m) == 0;
  return m;
}

void daw_win_midi_free(DAW_WIN_MIDI *m) {
  if (!m) {
    return;
  }
  if (m->kept) {
    atomic_store(&m->stop, 1);
    SetEvent(m->wake);
    pthread_join(m->keeper, NULL);
  }
  for (unsigned i = 0; i < atomic_load(&m->n_devs); i++) {
    daw_ring_fini(&m->devs[i]->ring);
    daw_ring_fini(&m->devs[i]->sx_ring);
    free(m->devs[i]);
  }
  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    out_free(m->out[k]);
  }
  if (m->wake) {
    CloseHandle(m->wake);
  }
  pthread_mutex_destroy(&m->lock);
  free(m);
}

/* the slot's rings and thread, once */
static int out_start(OUT_SLOT *o) {
  if (atomic_load(&o->live)) {
    return 1;
  }
  if ((!o->ring.slots && !daw_ring_init(&o->ring, sizeof(OUT_MSG), OUT_RING)) ||
      (!o->sx_ring.slots && !daw_ring_init(&o->sx_ring, 1, SX_RING))) {
    return 0;
  }
  o->wake = o->wake ? o->wake : CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!o->wake || daw_win_thread(&o->thread, out_run, o) != 0) {
    return 0;
  }
  atomic_store_explicit(&o->live, 1, memory_order_release);
  return 1;
}

void daw_win_midi_patch(DAW_WIN_MIDI *m, const char *const *names, size_t n) {
  for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    OUT_SLOT *o = m->out[k];
    const char *want = k < n && names[k] ? names[k] : "";
    if (strcmp(o->name, want) == 0 || !out_start(o)) {
      continue; /* this side alone writes the name */
    }
    pthread_mutex_lock(&o->lock);
    snprintf(o->name, sizeof o->name, "%s", want);
    pthread_mutex_unlock(&o->lock);
    atomic_fetch_add(&o->serial, 1);
    SetEvent(o->wake);
  }
}

void daw_win_midi_in_patch(DAW_WIN_MIDI *m, const char *const *names,
                           size_t n) {
  pthread_mutex_lock(&m->lock);
  for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    snprintf(m->patch[k], sizeof m->patch[k], "%s",
             k < n && names[k] ? names[k] : "");
  }
  for (unsigned i = 0; i < atomic_load(&m->n_devs); i++) {
    atomic_store(&m->devs[i]->slot, slot_for(m, m->devs[i]->name));
  }
  pthread_mutex_unlock(&m->lock);
}

void daw_win_midi_inputs(DAW_WIN_MIDI *m, char *buf, size_t len) {
  pthread_mutex_lock(&m->lock);
  snprintf(buf, len, "%s", m->open_names);
  pthread_mutex_unlock(&m->lock);
}
