#define _GNU_SOURCE

#include "vst3host.h"

#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

#include "io/futex.h"
#include "vst3_bundle.h"
#include "vst3proto.h"
#include "wine.h"

extern char **environ;

#define OFFLINE_LIMIT_NS 30000000000LL /* a block offline, at most */
#define SLICE_NS 20000000LL            /* a wait's sleep, at most */

#define TEXT_W 48    /* a value's text kept, at most */
#define EVENTS 256   /* the helper's unasked messages kept between reads */
#define INFLIGHT 64  /* requests asked whose replies haven't come, at most */
#define ASK_MS 10000 /* a request waited for, at most */
/* a text's reply waited for in the frame that asks (a quick plugin's
 * comes in it), at most */
#define TEXT_WAIT_MS 2
/* the oldest request in flight this long: the helper isn't answering --
 * asks fail at once, texts aren't waited for, until it catches up */
#define STUCK_NS 250000000LL

/* a request in flight (u1e): what its reply is for */
typedef enum {
  ASK_WAIT,    /* a caller waits for it (ask) */
  ASK_DROPPED, /* its caller gave up: the reply goes nowhere */
  ASK_TEXT,    /* a parameter's text, kept when it comes */
  ASK_STATE,   /* the state asked ahead, taken later */
} ASK_KIND;

typedef struct {
  ASK_KIND kind;
  uint32_t index; /* a text's parameter and the value it's for */
  float plain;
  int64_t at; /* asked then */
} ASKED;

typedef struct {
  DAW_BRIDGE b; /* first: a DAW_BRIDGE * is one of these */
  DAW_VST3_HOST *host;
  size_t size;
  pid_t pid;
  int pidfd;
  int sock; /* the control channel: written, and read unless rd says */
  /* a helper under wine (wine.h): the channel's way back, the blocks'
   * wakes (written, read), -1 else */
  int rd, wake_w, done_r;
  /* the helper's ends, ours too until it's up: wine's server opens them
   * as /proc/OUR PID/fd/N for it (wine.h) */
  int lent[5];
  /* each parameter's last text and the value it's for (NaN: none), the
   * value of the one in flight (NaN: none) */
  float *text_v, *ask_v;
  char (*text)[TEXT_W];
  uint32_t n_text;
  /* the requests in flight, oldest first (a ring): the helper answers in
   * order, so a reply is the oldest's (u1e) */
  ASKED asked[INFLIGHT];
  uint32_t head, n_asked;
  /* the state asked ahead: 1 in flight, 2 come (in got) */
  int got_state;
  void *got;
  uint32_t got_len;
  /* the helper's unasked messages a request's wait read (d6d), and
   * whether its editor is shown */
  DAW_VST3_EVENT events[EVENTS];
  uint32_t n_events;
  int editor;
  /* loading (u1d): the UI side's view of the helper -- up once it said
   * READY (asks wait for an answer only then), failed for good; its
   * type, the state to give it (a copy) and the time it has */
  int up, failed;
  const DAW_DEVICE_TYPE *type;
  void *state;
  size_t state_len;
  int64_t end;
  uint32_t rate; /* the block's, ours: the block's own copy can be scribbled */
} HOSTED;

static int64_t now_ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static int gone(const HOSTED *h) {
  struct pollfd p = {h->pidfd, POLLIN, 0};
  return poll(&p, 1, 0) > 0;
}

static int gone_op(DAW_BRIDGE *b) { return gone((HOSTED *)b); }

/* whether bundle's helper ran under wine with no X display (NI's plugins
 * die loading without one) */
static int wine_without_x(const char *bundle) {
  char d[64];
  return daw_wine_module(bundle, NULL, 0) && !daw_wine_display(d, sizeof d);
}

static void wake(DAW_BRIDGE *b) {
  HOSTED *h = (HOSTED *)b;
  if (h->wake_w >= 0) {
    ssize_t r = write(h->wake_w, "", 1); /* full: already woken */
    (void)r;
  } else {
    daw_futex_wake(&b->shm->request);
  }
}

/* done waited on for at most ts: its futex, or under wine its pipe's
 * byte (every one that came read: they're only wakes) */
static void nap(HOSTED *h, uint32_t d, const struct timespec *ts) {
  if (h->done_r < 0) {
    daw_futex_wait(&h->b.shm->done, d, ts);
    return;
  }
  struct pollfd p = {h->done_r, POLLIN, 0};
  if (poll(&p, 1, (int)(ts->tv_sec * 1000 + (ts->tv_nsec + 999999) / 1000000)) >
      0) {
    char buf[64];
    while (read(h->done_r, buf, sizeof buf) > 0) {
    }
  }
}

/* the realtime side's: spun a little (most answers are quick), then
 * slept on done in slices, the helper looked at between them */
static int wait_done(DAW_BRIDGE *b, uint32_t seq) {
  HOSTED *h = (HOSTED *)b;
  DAW_BRIDGE_SHM *s = b->shm;
  for (int i = 0; i < 256; i++) {
    if (atomic_load_explicit(&s->done, memory_order_acquire) == seq) {
      return 1;
    }
#if defined(__x86_64__) || defined(__i386__)
    _mm_pause();
#endif
  }
  const int64_t start = now_ns();
  const int64_t limit =
      h->host->offline
          ? OFFLINE_LIMIT_NS
          : (int64_t)(h->host->deadline * 1e9 * b->frames / h->rate);
  for (;;) {
    uint32_t d = atomic_load_explicit(&s->done, memory_order_acquire);
    if (d == seq) {
      return 1;
    }
    const int64_t left = start + limit - now_ns();
    if (left <= 0) {
      if (h->host->offline) {
        kill(h->pid, SIGKILL); /* hung: the render goes on without it */
        return -1;
      }
      return gone(h) ? -1 : 0;
    }
    const int64_t nap_ns = left < SLICE_NS ? left : SLICE_NS;
    struct timespec ts = {(time_t)(nap_ns / 1000000000),
                          (long)(nap_ns % 1000000000)};
    nap(h, d, &ts);
    if (atomic_load_explicit(&s->done, memory_order_acquire) != seq &&
        gone(h)) {
      return -1;
    }
  }
}

static const DAW_BRIDGE_OPS OPS = {wake, wait_done, gone_op};

/* fds the helper gets placed out of the low numbers it'll have them at,
 * so a dup2 onto 3 or 4 is never a no-op that leaves close-on-exec */
static int high_fd(int fd) {
  if (fd < 0 || fd > 10) {
    return fd;
  }
  int h = fcntl(fd, F_DUPFD_CLOEXEC, 11);
  close(fd);
  return h;
}

static void close_fd(int *fd) {
  if (*fd >= 0) {
    close(*fd);
    *fd = -1;
  }
}

static void unlend(HOSTED *h) {
  for (int k = 0; k < 5; k++) {
    close_fd(&h->lent[k]);
  }
}

static void quit(HOSTED *h) {
  DAW_BRIDGE_SHM *s = h->b.shm;
  unsigned ms = h->host->quit_ms ? h->host->quit_ms : 2000;
  if (s) {
    atomic_store_explicit(&s->state, DAW_BRIDGE_QUIT, memory_order_release);
    atomic_fetch_add_explicit(&s->request, 1, memory_order_release);
    wake(&h->b);
  }
  if (h->sock >= 0) {
    close(h->sock);
    h->sock = -1;
  }
  close_fd(&h->rd);
  close_fd(&h->wake_w);
  close_fd(&h->done_r);
  unlend(h);
  if (h->pid > 0) {
    struct pollfd p = {h->pidfd, POLLIN, 0};
    if (h->pidfd < 0 || poll(&p, 1, (int)ms) <= 0) {
      kill(h->pid, SIGKILL);
    }
    while (waitpid(h->pid, NULL, 0) < 0 && errno == EINTR) {
    }
    h->pid = -1;
  }
}

static void destroy(HOSTED *h) {
  quit(h);
  if (h->pidfd >= 0) {
    close(h->pidfd);
  }
  if (h->b.shm) {
    munmap(h->b.shm, h->size);
  }
  free(h->text_v);
  free(h->ask_v);
  free(h->text);
  free(h->got);
  free(h->state);
  free(h->b.value);
  free(h->b.dirty);
  free(h->b.dirty_list);
  free(h);
}

/* the helper, on the block (fd 3) and the socket (fd 4); its output
 * dropped unless $CTUI_DAW_VST3_LOG names a file for it */
static pid_t spawn(const char *helper, const DAW_BRIDGE_PLUGIN *pl, int mem,
                   int sock) {
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, mem, 3);
  posix_spawn_file_actions_adddup2(&fa, sock, 4);
  const char *log = getenv("CTUI_DAW_VST3_LOG");
  posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO,
                                   log && *log ? log : "/dev/null",
                                   O_WRONLY | O_CREAT | O_APPEND, 0644);
  posix_spawn_file_actions_adddup2(&fa, STDOUT_FILENO, STDERR_FILENO);
  char *argv[] = {(char *)helper, "host", (char *)pl->bundle, (char *)pl->cid,
                  NULL};
  pid_t pid;
  int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  return rc == 0 ? pid : -1;
}

/* the helper under wine (wine.h): the block, the channel's in and out,
 * the wakes' asked and done, its ends lent (h->lent: kept until it's
 * up) and named to it as our pid and their numbers; our ends into h
 * (sock, rd, wake_w, done_r). -1 if it couldn't start */
static pid_t spawn_wine(HOSTED *h, const DAW_BRIDGE_PLUGIN *pl, int mem) {
  /* [0] the channel in, [1] out, [2] asked, [3] done; [k][0] read */
  int p[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
  int ok = (h->lent[0] = fcntl(mem, F_DUPFD_CLOEXEC, 11)) >= 0;
  for (int k = 0; k < 4; k++) {
    ok = ok && pipe2(p[k], O_CLOEXEC) == 0;
  }
  /* the helper's: in's and asked's read ends, out's and done's write */
  for (int k = 0; ok && k < 4; k++) {
    int *end = &p[k][k == 1 || k == 3];
    h->lent[1 + k] = *end;
    *end = -1;
  }
  pid_t pid = -1;
  if (ok) {
    fcntl(p[2][1], F_SETFL, O_NONBLOCK); /* a wake never blocks the block */
    fcntl(p[3][0], F_SETFL, O_NONBLOCK);
    char fds[96];
    snprintf(fds, sizeof fds, "%d:%d,%d,%d,%d,%d", (int)getpid(), h->lent[0],
             h->lent[1], h->lent[2], h->lent[3], h->lent[4]);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    const char *log = getenv("CTUI_DAW_VST3_LOG");
    posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY,
                                     0);
    posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO,
                                     log && *log ? log : "/dev/null",
                                     O_WRONLY | O_CREAT | O_APPEND, 0644);
    posix_spawn_file_actions_adddup2(&fa, STDOUT_FILENO, STDERR_FILENO);
    pid = daw_wine_spawn("host", pl->bundle, pl->cid, fds, &fa);
    posix_spawn_file_actions_destroy(&fa);
  }
  if (pid < 0) {
    for (int k = 0; k < 4; k++) {
      close_fd(&p[k][0]);
      close_fd(&p[k][1]);
    }
    unlend(h);
    return -1;
  }
  h->sock = p[0][1];
  h->rd = p[1][0];
  h->wake_w = p[2][1];
  h->done_r = p[3][0];
  /* a write to a helper that's gone: EPIPE, not the end of the DAW */
  struct sigaction sa;
  if (sigaction(SIGPIPE, NULL, &sa) == 0 && sa.sa_handler == SIG_DFL) {
    signal(SIGPIPE, SIG_IGN);
  }
  return pid;
}

DAW_BRIDGE *daw_vst3_bridge_open(void *user, const DAW_SETUP *s,
                                 const void *data) {
  DAW_VST3_HOST *host = user;
  const DAW_BRIDGE_PLUGIN *pl = s->type ? s->type->plugin : NULL;
  host->error[0] = 0;
  if (!pl) {
    snprintf(host->error, sizeof host->error, "not a bridged type");
    return NULL;
  }
  HOSTED *h = calloc(1, sizeof(*h));
  if (!h) {
    return NULL;
  }
  h->host = host;
  h->pid = -1;
  h->pidfd = -1;
  h->sock = -1;
  h->rd = h->wake_w = h->done_r = -1;
  for (int k = 0; k < 5; k++) {
    h->lent[k] = -1;
  }
  h->size = daw_bridge_shm_size(s->max_block);
  char so[4096];
  const int wine = !daw_vst3_bundle_so(pl->bundle, so, sizeof so) &&
                   daw_wine_module(pl->bundle, NULL, 0);
  int mem = high_fd(memfd_create("ctui-daw-vst3", MFD_CLOEXEC));
  int sv[2] = {-1, -1};
  if (mem < 0 || ftruncate(mem, (off_t)h->size) != 0 ||
      (!wine && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0)) {
    snprintf(host->error, sizeof host->error, "no shared block: %s",
             strerror(errno));
    if (mem >= 0) {
      close(mem);
    }
    free(h);
    return NULL;
  }
  if (!wine) {
    sv[1] = high_fd(sv[1]);
    h->sock = sv[0];
  }
  h->b.shm = mmap(NULL, h->size, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
  if (h->b.shm == MAP_FAILED) {
    h->b.shm = NULL;
    close(mem);
    if (sv[1] >= 0) {
      close(sv[1]);
    }
    destroy(h);
    return NULL;
  }
  DAW_BRIDGE_SHM *shm = h->b.shm;
  shm->magic = DAW_BRIDGE_MAGIC;
  shm->version = DAW_BRIDGE_VERSION;
  shm->rate = s->rate;
  shm->max_block = s->max_block;
  shm->offline = (uint32_t)host->offline;
  h->b.max_block = s->max_block;
  h->b.offline = (uint32_t)host->offline;
  h->rate = s->rate;
  h->pid = wine ? spawn_wine(h, pl, mem) : spawn(host->helper, pl, mem, sv[1]);
  close(mem);
  if (sv[1] >= 0) {
    close(sv[1]);
  }
  if (h->pid < 0) {
    snprintf(host->error, sizeof host->error, "couldn't run %.200s",
             wine ? "ctui-daw-vst3.exe under wine (no $CTUI_DAW_WINE, no "
                    "helper or no wine)"
                  : host->helper);
    destroy(h);
    return NULL;
  }
  h->pidfd = (int)syscall(SYS_pidfd_open, h->pid, 0);
  h->type = s->type;
  h->end =
      now_ns() + (int64_t)(host->start_ms ? host->start_ms : 30000) * 1000000;
  const uint32_t n = pl->n_params ? pl->n_params : 1;
  h->b.ops = &OPS;
  h->b.value = calloc(n, sizeof(float));
  h->b.dirty = calloc(n, 1);
  h->b.dirty_list = calloc(n, sizeof(uint32_t));
  const DAW_BRIDGE_DATA *bd = data;
  if (bd && bd->state && bd->state_len && (h->state = malloc(bd->state_len))) {
    memcpy(h->state, bd->state, bd->state_len);
    h->state_len = bd->state_len;
  }
  if (!h->b.value || !h->b.dirty || !h->b.dirty_list ||
      (bd && bd->state && bd->state_len && !h->state)) {
    destroy(h);
    return NULL;
  }
  if (host->behind) {
    return &h->b; /* settled from the UI's tick (u1d) */
  }
  /* loading: until READY or FAILED, the helper ending, or the limit */
  while (atomic_load_explicit(&shm->state, memory_order_acquire) ==
             DAW_BRIDGE_STARTING &&
         !gone(h) && now_ns() < h->end) {
    struct timespec ts = {0, SLICE_NS};
    daw_futex_wait(&shm->state, DAW_BRIDGE_STARTING, &ts);
  }
  if (daw_vst3_bridge_settle(&h->b) != 1) {
    destroy(h);
    return NULL;
  }
  return &h->b;
}

int daw_vst3_bridge_settle(DAW_BRIDGE *b) {
  HOSTED *h = (HOSTED *)b;
  if (atomic_load_explicit(&b->ready, memory_order_relaxed)) {
    return 1;
  }
  if (h->failed) {
    return -1;
  }
  DAW_BRIDGE_SHM *shm = b->shm;
  const DAW_BRIDGE_PLUGIN *pl = h->type->plugin;
  const uint32_t st = atomic_load_explicit(&shm->state, memory_order_acquire);
  const int out = st == DAW_BRIDGE_STARTING && (gone(h) || now_ns() >= h->end);
  if (st == DAW_BRIDGE_STARTING && !out) {
    return 0;
  }
  unlend(h); /* up or not: the helper has its own by now */
  if (st != DAW_BRIDGE_READY) {
    snprintf(h->host->error, sizeof h->host->error, "%.100s: %.140s",
             pl->bundle,
             st == DAW_BRIDGE_FAILED ? shm->error
             : gone(h) && wine_without_x(pl->bundle)
                 ? "its helper ended loading it (wine had no X display: "
                   "install Xvfb)"
             : gone(h) ? "its helper ended loading it"
                       : "it took too long to load");
    h->failed = 1;
    atomic_store_explicit(&b->dead, 1, memory_order_relaxed);
    return -1;
  }
  h->up = 1;
  if (h->state && !daw_vst3_bridge_set_state(b, h->state, h->state_len)) {
    snprintf(h->host->error, sizeof h->host->error,
             "%.200s: its state wasn't taken", pl->bundle);
  }
  free(h->state);
  h->state = NULL;
  /* what the plugin has now, its patch or the state's: what the device
   * asked for meanwhile (set_param, all marked: nothing was known) is
   * sent only where it differs */
  const uint32_t n = pl->n_params;
  float *now = n ? malloc(n * sizeof(float)) : NULL;
  if (now) {
    memcpy(now, b->value, n * sizeof(float));
  }
  if (now && daw_vst3_bridge_get_params(b, h->type, now)) {
    uint32_t k = 0;
    for (uint32_t i = 0; i < b->n_dirty; i++) {
      const uint32_t x = b->dirty_list[i];
      if (b->value[x] != now[x]) {
        b->dirty_list[k++] = x;
      } else {
        b->dirty[x] = 0;
      }
    }
    b->n_dirty = k;
    for (uint32_t i = 0; i < n; i++) {
      if (!b->dirty[i]) {
        b->value[i] = now[i];
      }
    }
    b->known = 1;
  }
  free(now);
  /* the realtime side's from here */
  daw_bridge_take_buses(b);
  atomic_store_explicit(&b->ready, 1, memory_order_release);
  return 1;
}

void daw_vst3_bridge_close(void *user, DAW_BRIDGE *b) {
  (void)user;
  if (b) {
    destroy((HOSTED *)b);
  }
}

/* an unasked message of the helper's kept (the oldest dropped when
 * there's no room); 0 if it isn't one */
static int event(HOSTED *h, uint32_t kind, const void *d, uint32_t len) {
  if (kind < DAW_VST3_EV_CLOSED) {
    return 0;
  }
  DAW_VST3_EVENT e = {kind, 0, 0};
  if (len >= 4) {
    memcpy(&e.id, d, 4);
  }
  if (len >= 12) {
    memcpy(&e.value, (const char *)d + 4, 8);
  }
  if (kind == DAW_VST3_EV_CLOSED) {
    h->editor = 0;
  }
  if (h->n_events == EVENTS) {
    memmove(h->events, h->events + 1, (EVENTS - 1) * sizeof(*h->events));
    h->n_events--;
  }
  h->events[h->n_events++] = e;
  return 1;
}

/* --- requests in flight (u1e) ------------------------------------------- */

/* whether the helper's taking too long with what it was asked */
static int stuck(const HOSTED *h) {
  return h->n_asked && now_ns() - h->asked[h->head].at > STUCK_NS;
}

/* a request sent, what its reply's for queued; 0 if it can't be (not
 * loaded, gone, too many in flight) */
static int send_ask(HOSTED *h, ASK_KIND kind, uint32_t index, float plain,
                    uint32_t msg, const void *d, size_t len) {
  if (!h->up || h->sock < 0 || len > DAW_VST3_MSG_MAX ||
      h->n_asked == INFLIGHT ||
      !daw_vst3_send(h->sock, msg, d, (uint32_t)len, NULL, 0)) {
    return 0;
  }
  h->asked[(h->head + h->n_asked++) % INFLIGHT] =
      (ASKED){kind, index, plain, now_ns()};
  return 1;
}

/* the last request of kind still in flight given up on: its reply, when
 * it comes, goes nowhere */
static void drop_ask(HOSTED *h, ASK_KIND kind) {
  for (uint32_t k = h->n_asked; k-- > 0;) {
    ASKED *a = &h->asked[(h->head + k) % INFLIGHT];
    if (a->kind == kind) {
      a->kind = ASK_DROPPED;
      return;
    }
  }
}

/* ms to deadline (ns), rounded up; 0 past it */
static int left_ms(int64_t deadline) {
  const int64_t left = deadline - now_ns();
  return left <= 0 ? 0 : (int)((left + 999999) / 1000000);
}

/* the next reply by deadline (ns; 0: only what's come), the helper's
 * unasked messages before it kept: what it was for (the oldest in
 * flight, taken off) into who, its bytes (malloc'd) into data. 0 if none
 * came */
static int next_reply(HOSTED *h, int64_t deadline, ASKED *who, void **data,
                      uint32_t *len) {
  uint32_t k;
  int got = 0;
  while (h->sock >= 0 &&
         (got = daw_vst3_recv(h->rd >= 0 ? h->rd : h->sock, &k, data, len,
                              left_ms(deadline))) > 0) {
    if (k == DAW_VST3_REPLY && h->n_asked) {
      *who = h->asked[h->head];
      h->head = (h->head + 1) % INFLIGHT;
      h->n_asked--;
      return 1;
    }
    event(h, k, *data, *len); /* or a reply nothing asked: dropped */
    free(*data);
    *data = NULL;
  }
  if (h->sock >= 0 && got < 0) {
    /* past here the channel's out of step for good, its next header some
     * body's bytes: the helper ended, the restart's way takes over */
    kill(h->pid, SIGKILL);
    close(h->sock);
    h->sock = -1;
  }
  return 0;
}

/* a reply nobody waits for put where it goes (data's then its) */
static void answered(HOSTED *h, const ASKED *a, void *data, uint32_t len) {
  if (a->kind == ASK_TEXT && a->index < h->n_text) {
    const uint32_t i = a->index;
    const char *unit = h->type->params[i].unit;
    if (len && unit && unit[0] && !strstr(data, unit)) {
      snprintf(h->text[i], TEXT_W, "%.*s %s", (int)(TEXT_W - 8), (char *)data,
               unit);
    } else {
      snprintf(h->text[i], TEXT_W, "%s", len ? (char *)data : "");
    }
    h->text_v[i] = a->plain;
    if (h->ask_v[i] == a->plain) {
      h->ask_v[i] = NAN;
    }
  } else if (a->kind == ASK_STATE && h->got_state == 1) {
    h->got = data;
    h->got_len = len;
    h->got_state = 2;
    return;
  }
  free(data);
}

/* every reply that's come, put where it goes, waiting for none */
static void drain(HOSTED *h) {
  ASKED a;
  void *d;
  uint32_t len;
  while (next_reply(h, 0, &a, &d, &len)) {
    answered(h, &a, d, len);
  }
}

/* a request and its reply, 10 s at most -- none if the helper's stuck
 * with what it was asked before */
static int ask(HOSTED *h, uint32_t kind, const void *d, size_t len,
               void **reply, uint32_t *rlen) {
  *reply = NULL;
  drain(h); /* a late frame's replies are no sign of a stuck helper */
  if (stuck(h) || !send_ask(h, ASK_WAIT, 0, 0, kind, d, len)) {
    return 0;
  }
  const int64_t end = now_ns() + (int64_t)ASK_MS * 1000000;
  ASKED a;
  while (next_reply(h, end, &a, reply, rlen)) {
    if (a.kind == ASK_WAIT) {
      return 1;
    }
    answered(h, &a, *reply, *rlen);
    *reply = NULL;
  }
  drop_ask(h, ASK_WAIT);
  return 0;
}

int daw_vst3_bridge_editor(DAW_BRIDGE *b, int show, const char *title, int *w,
                           int *h, uint32_t *window, char *err, size_t cap) {
  HOSTED *x = (HOSTED *)b;
  size_t tl = show && title ? strlen(title) : 0;
  uint8_t *q = malloc(4 + tl + 1);
  void *r = NULL;
  uint32_t n = 0, a[4] = {0, 0, 0, 0}, on = show != 0;
  if (err && cap) {
    err[0] = 0;
  }
  if (!q) {
    return 0;
  }
  memcpy(q, &on, 4);
  memcpy(q + 4, title ? title : "", tl + 1);
  int ok = ask(x, DAW_VST3_SHOW_EDITOR, q, 4 + tl + 1, &r, &n) && n >= sizeof a;
  free(q);
  if (ok) {
    memcpy(a, r, sizeof a);
    ok = a[0] == 1;
    if (!ok && err && cap) {
      snprintf(err, cap, "%.*s", (int)(n - sizeof a), (char *)r + sizeof a);
    }
  } else if (err && cap) {
    snprintf(err, cap, "its helper didn't answer");
  }
  free(r);
  if (ok) {
    x->editor = show != 0; /* unanswered: as far as we know, as it was */
  }
  if (w) {
    *w = (int)a[1];
  }
  if (h) {
    *h = (int)a[2];
  }
  if (window) {
    *window = a[3];
  }
  return ok;
}

int daw_vst3_bridge_editor_shown(const DAW_BRIDGE *b) {
  return ((const HOSTED *)b)->editor;
}

int daw_vst3_bridge_events(DAW_BRIDGE *b, DAW_VST3_EVENT *out, int max) {
  HOSTED *h = (HOSTED *)b;
  drain(h); /* what's waiting on the socket, without waiting */
  int n = (int)h->n_events < max ? (int)h->n_events : max;
  memcpy(out, h->events, (size_t)n * sizeof(*out));
  memmove(h->events, h->events + n, (h->n_events - (uint32_t)n) * sizeof(*out));
  h->n_events -= (uint32_t)n;
  return n;
}

int daw_vst3_bridge_state_ask(DAW_BRIDGE *b) {
  HOSTED *h = (HOSTED *)b;
  if (h->got_state == 1) {
    return 1;
  }
  free(h->got); /* come and never taken: asked again, for now's */
  h->got = NULL;
  h->got_state = 0;
  if (stuck(h) || !send_ask(h, ASK_STATE, 0, 0, DAW_VST3_GET_STATE, NULL, 0)) {
    return 0;
  }
  h->got_state = 1;
  return 1;
}

int daw_vst3_bridge_state_take(DAW_BRIDGE *b, int64_t deadline, void **blob,
                               size_t *len) {
  HOSTED *h = (HOSTED *)b;
  ASKED a;
  void *d;
  uint32_t n;
  *blob = NULL;
  *len = 0;
  while (h->got_state == 1 && next_reply(h, deadline, &a, &d, &n)) {
    answered(h, &a, d, n);
  }
  if (h->got_state == 1) {
    drop_ask(h, ASK_STATE); /* too late: dropped when it comes */
  }
  const int ok = h->got_state == 2 && h->got_len >= 8;
  if (h->got_state == 2 && !h->got_len) {
    snprintf(h->host->error, sizeof h->host->error,
             "%.200s: its state is too big to keep: the last one stands",
             ((const DAW_BRIDGE_PLUGIN *)h->type->plugin)->bundle);
  }
  if (ok) {
    *blob = h->got;
    *len = h->got_len;
  } else {
    free(h->got);
  }
  h->got = NULL;
  h->got_state = 0;
  return ok;
}

int64_t daw_vst3_deadline(unsigned ms) {
  return now_ns() + (int64_t)ms * 1000000;
}

int daw_vst3_bridge_get_state(DAW_BRIDGE *b, void **blob, size_t *len) {
  *blob = NULL;
  *len = 0;
  return daw_vst3_bridge_state_ask(b) &&
         daw_vst3_bridge_state_take(b, daw_vst3_deadline(ASK_MS), blob, len);
}

int daw_vst3_bridge_set_state(DAW_BRIDGE *b, const void *blob, size_t len) {
  void *r = NULL;
  uint32_t n = 0, ok = 0;
  if (ask((HOSTED *)b, DAW_VST3_SET_STATE, blob, len, &r, &n) &&
      n == sizeof ok) {
    memcpy(&ok, r, sizeof ok);
  }
  free(r);
  return ok == 1;
}

int daw_vst3_bridge_get_params(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                               float *plain) {
  const DAW_BRIDGE_PLUGIN *pl = t->plugin;
  void *r = NULL;
  uint32_t n = 0;
  if (!pl || !ask((HOSTED *)b, DAW_VST3_GET_PARAMS, NULL, 0, &r, &n) ||
      n % 12) {
    free(r);
    return 0;
  }
  /* by id: the type's order is the scan's, the reply the plugin's now */
  for (uint32_t k = 0, i = 0; k < n / 12; k++) {
    uint32_t id;
    double v;
    memcpy(&id, (char *)r + k * 12, 4);
    memcpy(&v, (char *)r + k * 12 + 4, 8);
    uint32_t tries = 0;
    while (tries < pl->n_params && pl->ids[i] != id) {
      i = (i + 1) % pl->n_params;
      tries++;
    }
    if (tries == pl->n_params) {
      continue;
    }
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    plain[i] =
        pl->steps[i] > 0 ? (float)floor(v * pl->steps[i] + 0.5) : (float)v;
  }
  free(r);
  return 1;
}

static double to_norm(const DAW_BRIDGE_PLUGIN *pl, uint32_t i, float v) {
  double x = pl->steps[i] > 0 ? (double)v / pl->steps[i] : v;
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

int daw_vst3_bridge_text(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                         uint32_t index, float plain, char *buf, size_t cap) {
  HOSTED *h = (HOSTED *)b;
  const DAW_BRIDGE_PLUGIN *pl = t->plugin;
  if (!pl || index >= pl->n_params || !cap || !h->up) {
    return 0; /* not loaded yet (u1d): nothing to keep */
  }
  if (!h->text) {
    h->text_v = malloc(pl->n_params * sizeof(*h->text_v));
    h->ask_v = malloc(pl->n_params * sizeof(*h->ask_v));
    h->text = calloc(pl->n_params, sizeof(*h->text));
    if (!h->text_v || !h->ask_v || !h->text) {
      free(h->text_v);
      free(h->ask_v);
      free(h->text);
      h->text_v = h->ask_v = NULL;
      h->text = NULL;
      return 0;
    }
    for (uint32_t i = 0; i < pl->n_params; i++) {
      h->text_v[i] = h->ask_v[i] = NAN;
    }
    h->n_text = pl->n_params;
  }
  drain(h);
  /* asked unless it's known or on its way; never waited for past a
   * moment (u1e): a slow controller's text comes on a later frame */
  if (h->text_v[index] != plain && h->ask_v[index] != plain && !stuck(h)) {
    uint8_t q[12];
    const double v = to_norm(pl, index, plain);
    memcpy(q, &pl->ids[index], 4);
    memcpy(q + 4, &v, 8);
    if (send_ask(h, ASK_TEXT, index, plain, DAW_VST3_TEXT, q, sizeof q)) {
      h->ask_v[index] = plain;
    }
  }
  const int64_t end = now_ns() + TEXT_WAIT_MS * 1000000LL;
  ASKED a;
  void *d;
  uint32_t n;
  while (h->text_v[index] != plain && h->ask_v[index] == plain && !stuck(h) &&
         next_reply(h, end, &a, &d, &n)) {
    answered(h, &a, d, n);
  }
  /* the text for plain; or, its own on the way, the last one it gave (a
   * drag's: one frame behind) -- not a stuck helper's */
  const int now = h->text_v[index] == plain;
  if (!h->text[index][0] || (!now && (h->ask_v[index] != plain || stuck(h)))) {
    return 0;
  }
  snprintf(buf, cap, "%s", h->text[index]);
  return 1;
}

int daw_vst3_bridge_parse(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                          uint32_t index, const char *text, float *plain) {
  const DAW_BRIDGE_PLUGIN *pl = t->plugin;
  if (!pl || index >= pl->n_params) {
    return 0;
  }
  size_t len = strlen(text);
  uint8_t *q = malloc(4 + len);
  if (!q) {
    return 0;
  }
  memcpy(q, &pl->ids[index], 4);
  memcpy(q + 4, text, len);
  void *r = NULL;
  uint32_t n = 0;
  double v;
  int ok =
      ask((HOSTED *)b, DAW_VST3_PARSE, q, 4 + len, &r, &n) && n == sizeof v;
  free(q);
  if (ok) {
    memcpy(&v, r, sizeof v);
    *plain = pl->steps[index] > 0 ? (float)floor(v * pl->steps[index] + 0.5)
                                  : (float)v;
  }
  free(r);
  return ok;
}

int daw_vst3_bridge_pid(const DAW_BRIDGE *b) {
  return b ? (int)((const HOSTED *)b)->pid : -1;
}
