#define _GNU_SOURCE

#include "runloop.h"

#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define MAX_FDS 64
#define MAX_TIMERS 64

struct DAW_VST3_LOOP {
  struct Steinberg_Linux_IRunLoop loop; /* first: the loop is the object */
  struct Steinberg_FUnknown *outer;     /* NULL: the host context's */
};

typedef struct {
  struct Steinberg_Linux_IEventHandler *h;
  int fd;
  const DAW_VST3_LOOP *by;
} FD;

typedef struct {
  struct Steinberg_Linux_ITimerHandler *h;
  int64_t ms, next;
  const DAW_VST3_LOOP *by;
} TIMER;

/* the process's: one plugin a process, its main thread's */
static FD fds[MAX_FDS];
static int n_fds;
static TIMER timers[MAX_TIMERS];
static int n_timers;

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* --- the interface -------------------------------------------------------- */

static Steinberg_tresult l_qi(void *s, const Steinberg_TUID iid, void **obj) {
  DAW_VST3_LOOP *l = s;
  if (daw_vst3_tuid_eq(iid, Steinberg_Linux_IRunLoop_iid) ||
      (!l->outer && daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid))) {
    *obj = &l->loop;
    return Steinberg_kResultOk;
  }
  if (l->outer) {
    return l->outer->lpVtbl->queryInterface(l->outer, iid, obj);
  }
  *obj = NULL;
  return Steinberg_kNoInterface;
}

/* its owner's (the process, an editor): counts aren't what frees it */
static Steinberg_uint32 one(void *self) {
  (void)self;
  return 1;
}

static Steinberg_tresult l_handler(void *s,
                                   struct Steinberg_Linux_IEventHandler *h,
                                   Steinberg_Linux_FileDescriptor fd) {
  if (!h || fd < 0 || n_fds == MAX_FDS) {
    return Steinberg_kInvalidArgument;
  }
  h->lpVtbl->addRef(h);
  fds[n_fds++] = (FD){h, fd, s};
  return Steinberg_kResultOk;
}

static Steinberg_tresult l_unhandler(void *s,
                                     struct Steinberg_Linux_IEventHandler *h) {
  (void)s; /* through whichever loop: it's one */
  int found = 0;
  for (int i = 0; i < n_fds;) {
    if (fds[i].h == h) {
      h->lpVtbl->release(h);
      fds[i] = fds[--n_fds];
      found = 1;
    } else {
      i++;
    }
  }
  return found ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult l_timer(void *s,
                                 struct Steinberg_Linux_ITimerHandler *h,
                                 Steinberg_Linux_TimerInterval ms) {
  if (!h || n_timers == MAX_TIMERS) {
    return Steinberg_kInvalidArgument;
  }
  h->lpVtbl->addRef(h);
  const int64_t every = ms ? (int64_t)ms : 1;
  timers[n_timers++] = (TIMER){h, every, now_ms() + every, s};
  return Steinberg_kResultOk;
}

static Steinberg_tresult l_untimer(void *s,
                                   struct Steinberg_Linux_ITimerHandler *h) {
  (void)s;
  int found = 0;
  for (int i = 0; i < n_timers;) {
    if (timers[i].h == h) {
      h->lpVtbl->release(h);
      timers[i] = timers[--n_timers];
      found = 1;
    } else {
      i++;
    }
  }
  return found ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static struct Steinberg_Linux_IRunLoopVtbl loop_vt = {
    l_qi, one, one, l_handler, l_unhandler, l_timer, l_untimer};

static DAW_VST3_LOOP global = {{&loop_vt}, NULL};

struct Steinberg_Linux_IRunLoop *daw_vst3_loop(void) { return &global.loop; }

DAW_VST3_LOOP *daw_vst3_loop_new(struct Steinberg_FUnknown *outer) {
  DAW_VST3_LOOP *l = calloc(1, sizeof(*l));
  if (l) {
    l->loop.lpVtbl = &loop_vt;
    l->outer = outer;
  }
  return l;
}

struct Steinberg_Linux_IRunLoop *daw_vst3_loop_iface(DAW_VST3_LOOP *l) {
  return &l->loop;
}

/* what by registered let go (NULL: everything) */
static void drop(const DAW_VST3_LOOP *by) {
  for (int i = 0; i < n_fds;) {
    if (!by || fds[i].by == by) {
      fds[i].h->lpVtbl->release(fds[i].h);
      fds[i] = fds[--n_fds];
    } else {
      i++;
    }
  }
  for (int i = 0; i < n_timers;) {
    if (!by || timers[i].by == by) {
      timers[i].h->lpVtbl->release(timers[i].h);
      timers[i] = timers[--n_timers];
    } else {
      i++;
    }
  }
}

void daw_vst3_loop_free(DAW_VST3_LOOP *l) {
  if (l) {
    drop(l);
    free(l);
  }
}

void daw_vst3_loop_reset(void) { drop(NULL); }

int daw_vst3_loop_fds(void) { return n_fds; }

int daw_vst3_loop_timers(void) { return n_timers; }

/* --- served --------------------------------------------------------------- */

int daw_vst3_loop_poll(struct pollfd *p, int max, int *timeout) {
  int n = 0;
  for (int i = 0; i < n_fds && n < max; i++) {
    p[n++] = (struct pollfd){fds[i].fd, POLLIN, 0};
  }
  const int64_t now = now_ms();
  for (int i = 0; i < n_timers; i++) {
    int64_t wait = timers[i].next - now;
    wait = wait < 0 ? 0 : wait;
    if (*timeout < 0 || wait < *timeout) {
      *timeout = (int)wait;
    }
  }
  return n;
}

static int fd_still(struct Steinberg_Linux_IEventHandler *h, int fd) {
  for (int i = 0; i < n_fds; i++) {
    if (fds[i].h == h && fds[i].fd == fd) {
      return 1;
    }
  }
  return 0;
}

static int timer_still(struct Steinberg_Linux_ITimerHandler *h) {
  for (int i = 0; i < n_timers; i++) {
    if (timers[i].h == h) {
      return 1;
    }
  }
  return 0;
}

/* what's due taken first, held, then told: a handler may register or
 * unregister any of them meanwhile (one gone before its turn isn't told) */
void daw_vst3_loop_dispatch(const struct pollfd *p, int n) {
  struct {
    struct Steinberg_Linux_IEventHandler *h;
    int fd;
  } ready[MAX_FDS];
  int n_ready = 0;
  for (int k = 0; k < n; k++) {
    if (!(p[k].revents & (POLLIN | POLLHUP | POLLERR))) {
      continue;
    }
    for (int i = 0; i < n_fds && n_ready < MAX_FDS; i++) {
      if (fds[i].fd == p[k].fd) {
        fds[i].h->lpVtbl->addRef(fds[i].h);
        ready[n_ready].h = fds[i].h;
        ready[n_ready++].fd = p[k].fd;
        break;
      }
    }
  }
  for (int i = 0; i < n_ready; i++) {
    if (fd_still(ready[i].h, ready[i].fd)) {
      ready[i].h->lpVtbl->onFDIsSet(ready[i].h, ready[i].fd);
    }
    ready[i].h->lpVtbl->release(ready[i].h);
  }
  struct Steinberg_Linux_ITimerHandler *due[MAX_TIMERS];
  int n_due = 0;
  const int64_t now = now_ms();
  for (int i = 0; i < n_timers; i++) {
    if (timers[i].next <= now) {
      timers[i].next = now + timers[i].ms;
      timers[i].h->lpVtbl->addRef(timers[i].h);
      due[n_due++] = timers[i].h;
    }
  }
  for (int i = 0; i < n_due; i++) {
    if (timer_still(due[i])) {
      due[i]->lpVtbl->onTimer(due[i]);
    }
    due[i]->lpVtbl->release(due[i]);
  }
}
