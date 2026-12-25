#define _GNU_SOURCE

#include "vst3host.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

#include "vst3link.h"
#include "vst3proto_kinds.h"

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
  DAW_VST3_LINK *link; /* the helper, the block, the channel (vst3link.h) */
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
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static int gone(const HOSTED *h) { return daw_vst3_link_gone(h->link); }

static int gone_op(DAW_BRIDGE *bridge) { return gone((HOSTED *)bridge); }

static void wake(DAW_BRIDGE *bridge) {
  daw_vst3_link_wake(((HOSTED *)bridge)->link);
}

/* the realtime side's: spun a little (most answers are quick), then
 * slept on done in slices, the helper looked at between them */
static int wait_done(DAW_BRIDGE *bridge, uint32_t seq) {
  HOSTED *h = (HOSTED *)bridge;
  DAW_BRIDGE_SHM *shm = bridge->shm;

  for (int i = 0; i < 256; i++) {
    if (atomic_load_explicit(&shm->done, memory_order_acquire) == seq) {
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
          : (int64_t)(h->host->deadline * 1e9 * bridge->frames / h->rate);

  for (;;) {
    uint32_t d = atomic_load_explicit(&shm->done, memory_order_acquire);
    if (d == seq) {
      return 1;
    }

    const int64_t left = start + limit - now_ns();
    if (left <= 0) {
      if (h->host->offline) {
        daw_vst3_link_kill(h->link); /* hung: the render goes on without it */
        return -1;
      }

      return gone(h) ? -1 : 0;
    }

    daw_vst3_link_nap(h->link, d, left < SLICE_NS ? left : SLICE_NS);
    if (atomic_load_explicit(&shm->done, memory_order_acquire) != seq &&
        gone(h)) {
      return -1;
    }
  }
}

static const DAW_BRIDGE_OPS OPS = {wake, wait_done, gone_op};

static void destroy(HOSTED *h) {
  if (h->link) {
    DAW_BRIDGE_SHM *shm = h->b.shm;
    atomic_store_explicit(&shm->state, DAW_BRIDGE_QUIT, memory_order_release);
    atomic_fetch_add_explicit(&shm->request, 1, memory_order_release);
    daw_vst3_link_wake(h->link);
    daw_vst3_link_quit(h->link, h->host->quit_ms ? h->host->quit_ms : 2000);
    daw_vst3_link_free(h->link);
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

DAW_BRIDGE *daw_vst3_bridge_open(void *user, const DAW_SETUP *setup,
                                 const void *data) {
  DAW_VST3_HOST *host = user;
  const DAW_BRIDGE_PLUGIN *plugin = setup->type ? setup->type->plugin : NULL;

  host->error[0] = 0;
  if (!plugin) {
    snprintf(host->error, sizeof host->error, "not a bridged type");
    return NULL;
  }

  HOSTED *h = calloc(1, sizeof(*h));
  if (!h) {
    return NULL;
  }

  h->host = host;
  h->link = daw_vst3_link_new(plugin, daw_bridge_shm_size(setup->max_block),
                              host->error, sizeof host->error);

  if (!h->link) {
    free(h);
    return NULL;
  }

  h->b.shm = daw_vst3_link_shm(h->link);
  DAW_BRIDGE_SHM *shm = h->b.shm;

  shm->magic = DAW_BRIDGE_MAGIC;
  shm->version = DAW_BRIDGE_VERSION;
  shm->rate = setup->rate;
  shm->max_block = setup->max_block;
  shm->offline = (uint32_t)host->offline;
  h->b.max_block = setup->max_block;
  h->b.offline = (uint32_t)host->offline;
  h->rate = setup->rate;

  if (!daw_vst3_link_start(h->link, host->helper, plugin, host->error,
                           sizeof host->error)) {
    destroy(h);
    return NULL;
  }

  h->type = setup->type;
  h->end =
      now_ns() + (int64_t)(host->start_ms ? host->start_ms : 30000) * 1000000;
  const uint32_t n_params = plugin->n_params ? plugin->n_params : 1;

  h->b.ops = &OPS;
  h->b.value = calloc(n_params, sizeof(float));
  h->b.dirty = calloc(n_params, 1);
  h->b.dirty_list = calloc(n_params, sizeof(uint32_t));
  const DAW_BRIDGE_DATA *other_data = data;

  if (other_data && other_data->state && other_data->state_len &&
      (h->state = malloc(other_data->state_len))) {
    memcpy(h->state, other_data->state, other_data->state_len);
    h->state_len = other_data->state_len;
  }

  if (!h->b.value || !h->b.dirty || !h->b.dirty_list ||
      (other_data && other_data->state && other_data->state_len && !h->state)) {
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
    daw_vst3_link_nap_starting(h->link, SLICE_NS);
  }

  if (daw_vst3_bridge_settle(&h->b) != 1) {
    destroy(h);
    return NULL;
  }

  return &h->b;
}

int daw_vst3_bridge_settle(DAW_BRIDGE *bridge) {
  HOSTED *h = (HOSTED *)bridge;
  if (atomic_load_explicit(&bridge->ready, memory_order_relaxed)) {
    return 1;
  }

  if (h->failed) {
    return -1;
  }

  DAW_BRIDGE_SHM *shm = bridge->shm;
  const DAW_BRIDGE_PLUGIN *plugin = h->type->plugin;
  const uint32_t st = atomic_load_explicit(&shm->state, memory_order_acquire);
  const int out = st == DAW_BRIDGE_STARTING && (gone(h) || now_ns() >= h->end);

  if (st == DAW_BRIDGE_STARTING && !out) {
    return 0;
  }

  daw_vst3_link_up(h->link);
  if (st != DAW_BRIDGE_READY) {
    if (st != DAW_BRIDGE_FAILED && gone(h)) {
      snprintf(h->host->error, sizeof h->host->error,
               "%.100s: its helper ended loading it%.80s", plugin->bundle,
               daw_vst3_link_hint(plugin));
    }

    else {
      snprintf(h->host->error, sizeof h->host->error, "%.100s: %.140s",
               plugin->bundle,
               st == DAW_BRIDGE_FAILED ? shm->error
                                       : "it took too long to load");
    }

    h->failed = 1;
    atomic_store_explicit(&bridge->dead, 1, memory_order_relaxed);
    return -1;
  }

  h->up = 1;
  if (h->state && !daw_vst3_bridge_set_state(bridge, h->state, h->state_len)) {
    snprintf(h->host->error, sizeof h->host->error,
             "%.200s: its state wasn't taken", plugin->bundle);
  }

  free(h->state);
  h->state = NULL;
  /* what the plugin has now, its patch or the state's: what the device
   * asked for meanwhile (set_param, all marked: nothing was known) is
   * sent only where it differs */
  const uint32_t n_params = plugin->n_params;
  float *now = n_params ? malloc(n_params * sizeof(float)) : NULL;

  if (now) {
    memcpy(now, bridge->value, n_params * sizeof(float));
  }

  if (now && daw_vst3_bridge_get_params(bridge, h->type, now)) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < bridge->n_dirty; i++) {
      const uint32_t x = bridge->dirty_list[i];
      if (bridge->value[x] != now[x]) {
        bridge->dirty_list[count++] = x;
      }

      else {
        bridge->dirty[x] = 0;
      }
    }

    bridge->n_dirty = count;
    for (uint32_t i = 0; i < n_params; i++) {
      if (!bridge->dirty[i]) {
        bridge->value[i] = now[i];
      }
    }

    bridge->known = 1;
  }

  free(now);
  /* the realtime side's from here */
  daw_bridge_take_buses(bridge);
  atomic_store_explicit(&bridge->ready, 1, memory_order_release);

  return 1;
}

void daw_vst3_bridge_close(void *user, DAW_BRIDGE *bridge) {
  (void)user;
  if (bridge) {
    destroy((HOSTED *)bridge);
  }
}

/* an unasked message of the helper's kept (the oldest dropped when
 * there's no room); 0 if it isn't one */
static int event(HOSTED *h, uint32_t kind, const void *ctx, uint32_t len) {
  if (kind < DAW_VST3_EV_CLOSED) {
    return 0;
  }

  DAW_VST3_EVENT event = {kind, 0, 0};
  if (len >= 4) {
    memcpy(&event.id, ctx, 4);
  }

  if (len >= 12) {
    memcpy(&event.value, (const char *)ctx + 4, 8);
  }

  if (kind == DAW_VST3_EV_CLOSED) {
    h->editor = 0;
  }

  if (h->n_events == EVENTS) {
    memmove(h->events, h->events + 1, (EVENTS - 1) * sizeof(*h->events));
    h->n_events--;
  }

  h->events[h->n_events++] = event;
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
                    uint32_t msg, const void *ctx, size_t len) {
  if (!h->up || !daw_vst3_link_open(h->link) || len > DAW_VST3_MSG_MAX ||
      h->n_asked == INFLIGHT ||
      !daw_vst3_link_send(h->link, msg, ctx, (uint32_t)len)) {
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
    ASKED *asked = &h->asked[(h->head + k) % INFLIGHT];
    if (asked->kind == kind) {
      asked->kind = ASK_DROPPED;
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
  uint32_t idx;
  int got = 0;

  while (daw_vst3_link_open(h->link) &&
         (got = daw_vst3_link_recv(h->link, &idx, data, len,
                                   left_ms(deadline))) > 0) {
    if (idx == DAW_VST3_REPLY && h->n_asked) {
      *who = h->asked[h->head];
      h->head = (h->head + 1) % INFLIGHT;
      h->n_asked--;

      return 1;
    }

    event(h, idx, *data, *len); /* or a reply nothing asked: dropped */
    free(*data);
    *data = NULL;
  }

  if (got < 0) {
    /* past here the channel's out of step for good, its next header some
     * body's bytes: the helper ended, the restart's way takes over */
    daw_vst3_link_kill(h->link);
    daw_vst3_link_hang_up(h->link);
  }

  return 0;
}

/* a reply nobody waits for put where it goes (data's then its) */
static void answered(HOSTED *h, const ASKED *asked, void *data, uint32_t len) {
  if (asked->kind == ASK_TEXT && asked->index < h->n_text) {
    const uint32_t i = asked->index;
    const char *unit = h->type->params[i].unit;

    if (len && unit && unit[0] && !strstr(data, unit)) {
      snprintf(h->text[i], TEXT_W, "%.*s %s", (int)(TEXT_W - 8), (char *)data,
               unit);
    }

    else {
      snprintf(h->text[i], TEXT_W, "%s", len ? (char *)data : "");
    }

    h->text_v[i] = asked->plain;
    if (h->ask_v[i] == asked->plain) {
      h->ask_v[i] = NAN;
    }
  }

  else if (asked->kind == ASK_STATE && h->got_state == 1) {
    h->got = data;
    h->got_len = len;
    h->got_state = 2;

    return;
  }

  free(data);
}

/* every reply that's come, put where it goes, waiting for none */
static void drain(HOSTED *h) {
  ASKED asked;
  void *ctx;
  uint32_t len;

  while (next_reply(h, 0, &asked, &ctx, &len)) {
    answered(h, &asked, ctx, len);
  }
}

/* a request and its reply, 10 s at most -- none if the helper's stuck
 * with what it was asked before */
static int ask(HOSTED *h, uint32_t kind, const void *ctx, size_t len,
               void **reply, uint32_t *rlen) {
  *reply = NULL;
  drain(h); /* a late frame's replies are no sign of a stuck helper */

  if (stuck(h) || !send_ask(h, ASK_WAIT, 0, 0, kind, ctx, len)) {
    return 0;
  }

  const int64_t end = now_ns() + (int64_t)ASK_MS * 1000000;
  ASKED asked;

  while (next_reply(h, end, &asked, reply, rlen)) {
    if (asked.kind == ASK_WAIT) {
      return 1;
    }

    answered(h, &asked, *reply, *rlen);
    *reply = NULL;
  }

  drop_ask(h, ASK_WAIT);
  return 0;
}

int daw_vst3_bridge_editor(DAW_BRIDGE *bridge, int show, const char *title,
                           int *w, int *h, uint32_t *window, char *err,
                           size_t cap) {
  HOSTED *x = (HOSTED *)bridge;
  size_t len = show && title ? strlen(title) : 0;
  uint8_t *q = malloc(4 + len + 1);
  void *grown = NULL;
  uint32_t count = 0;
  uint32_t a[4] = {0, 0, 0, 0};
  uint32_t on = show != 0;

  if (err && cap) {
    err[0] = 0;
  }

  if (!q) {
    return 0;
  }

  if (show) {
    daw_vst3_link_front(x->link);
  }

  memcpy(q, &on, 4);
  memcpy(q + 4, title ? title : "", len + 1);
  int ok = ask(x, DAW_VST3_SHOW_EDITOR, q, 4 + len + 1, &grown, &count) &&
           count >= sizeof a;

  free(q);
  if (ok) {
    memcpy(a, grown, sizeof a);
    ok = a[0] == 1;

    if (!ok && err && cap) {
      snprintf(err, cap, "%.*s", (int)(count - sizeof a),
               (char *)grown + sizeof a);
    }
  }

  else if (err && cap) {
    snprintf(err, cap, "its helper didn't answer");
  }

  free(grown);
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

int daw_vst3_bridge_editor_shown(const DAW_BRIDGE *bridge) {
  return ((const HOSTED *)bridge)->editor;
}

int daw_vst3_bridge_events(DAW_BRIDGE *bridge, DAW_VST3_EVENT *out, int max) {
  HOSTED *h = (HOSTED *)bridge;
  drain(h); /* what's waiting on the socket, without waiting */
  int n_events = (int)h->n_events < max ? (int)h->n_events : max;

  memcpy(out, h->events, (size_t)n_events * sizeof(*out));
  memmove(h->events, h->events + n_events,
          (h->n_events - (uint32_t)n_events) * sizeof(*out));
  h->n_events -= (uint32_t)n_events;

  return n_events;
}

int daw_vst3_bridge_state_ask(DAW_BRIDGE *bridge) {
  HOSTED *h = (HOSTED *)bridge;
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

int daw_vst3_bridge_state_take(DAW_BRIDGE *bridge, int64_t deadline,
                               void **blob, size_t *len) {
  HOSTED *h = (HOSTED *)bridge;
  ASKED asked;
  void *ctx;
  uint32_t count;

  *blob = NULL;
  *len = 0;

  while (h->got_state == 1 && next_reply(h, deadline, &asked, &ctx, &count)) {
    answered(h, &asked, ctx, count);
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
  }

  else {
    free(h->got);
  }

  h->got = NULL;
  h->got_state = 0;
  return ok;
}

int64_t daw_vst3_deadline(unsigned ms) {
  return now_ns() + (int64_t)ms * 1000000;
}

int daw_vst3_bridge_get_state(DAW_BRIDGE *bridge, void **blob, size_t *len) {
  *blob = NULL;
  *len = 0;
  return daw_vst3_bridge_state_ask(bridge) &&
         daw_vst3_bridge_state_take(bridge, daw_vst3_deadline(ASK_MS), blob,
                                    len);
}

int daw_vst3_bridge_set_state(DAW_BRIDGE *bridge, const void *blob,
                              size_t len) {
  void *grown = NULL;
  uint32_t count = 0;
  uint32_t ok = 0;

  if (ask((HOSTED *)bridge, DAW_VST3_SET_STATE, blob, len, &grown, &count) &&
      count == sizeof ok) {
    memcpy(&ok, grown, sizeof ok);
  }

  free(grown);
  return ok == 1;
}

int daw_vst3_bridge_get_params(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                               float *plain) {
  const DAW_BRIDGE_PLUGIN *plugin = type->plugin;
  void *grown = NULL;
  uint32_t count = 0;

  if (!plugin ||
      !ask((HOSTED *)bridge, DAW_VST3_GET_PARAMS, NULL, 0, &grown, &count) ||
      count % 12) {
    free(grown);
    return 0;
  }

  /* by id: the type's order is the scan's, the reply the plugin's now */
  for (uint32_t k = 0, i = 0; k < count / 12; k++) {
    uint32_t id;
    double value;

    memcpy(&id, (char *)grown + k * 12, 4);
    memcpy(&value, (char *)grown + k * 12 + 4, 8);
    uint32_t tries = 0;

    while (tries < plugin->n_params && plugin->ids[i] != id) {
      i = (i + 1) % plugin->n_params;
      tries++;
    }

    if (tries == plugin->n_params) {
      continue;
    }

    value = value < 0 ? 0 : value > 1 ? 1 : value;
    plain[i] = plugin->steps[i] > 0
                   ? (float)floor(value * plugin->steps[i] + 0.5)
                   : (float)value;
  }

  free(grown);
  return 1;
}

static double to_norm(const DAW_BRIDGE_PLUGIN *plugin, uint32_t i,
                      float value) {
  double x = plugin->steps[i] > 0 ? (double)value / plugin->steps[i] : value;
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

int daw_vst3_bridge_text(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                         uint32_t index, float plain, char *buf, size_t cap) {
  HOSTED *h = (HOSTED *)bridge;
  const DAW_BRIDGE_PLUGIN *plugin = type->plugin;

  if (!plugin || index >= plugin->n_params || !cap || !h->up) {
    return 0; /* not loaded yet (u1d): nothing to keep */
  }

  if (!h->text) {
    h->text_v = malloc(plugin->n_params * sizeof(*h->text_v));
    h->ask_v = malloc(plugin->n_params * sizeof(*h->ask_v));
    h->text = calloc(plugin->n_params, sizeof(*h->text));

    if (!h->text_v || !h->ask_v || !h->text) {
      free(h->text_v);
      free(h->ask_v);
      free(h->text);
      h->text_v = h->ask_v = NULL;
      h->text = NULL;

      return 0;
    }

    for (uint32_t i = 0; i < plugin->n_params; i++) {
      h->text_v[i] = h->ask_v[i] = NAN;
    }

    h->n_text = plugin->n_params;
  }

  drain(h);
  /* asked unless it's known or on its way; never waited for past a
   * moment (u1e): a slow controller's text comes on a later frame */
  if (h->text_v[index] != plain && h->ask_v[index] != plain && !stuck(h)) {
    uint8_t q[12];
    const double value = to_norm(plugin, index, plain);

    memcpy(q, &plugin->ids[index], 4);
    memcpy(q + 4, &value, 8);

    if (send_ask(h, ASK_TEXT, index, plain, DAW_VST3_TEXT, q, sizeof q)) {
      h->ask_v[index] = plain;
    }
  }

  const int64_t end = now_ns() + TEXT_WAIT_MS * 1000000LL;
  ASKED asked;
  void *ctx;
  uint32_t count;

  while (h->text_v[index] != plain && h->ask_v[index] == plain && !stuck(h) &&
         next_reply(h, end, &asked, &ctx, &count)) {
    answered(h, &asked, ctx, count);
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

int daw_vst3_bridge_parse(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                          uint32_t index, const char *text, float *plain) {
  const DAW_BRIDGE_PLUGIN *plugin = type->plugin;
  if (!plugin || index >= plugin->n_params) {
    return 0;
  }

  size_t len = strlen(text);
  uint8_t *q = malloc(4 + len);

  if (!q) {
    return 0;
  }

  memcpy(q, &plugin->ids[index], 4);
  memcpy(q + 4, text, len);
  void *grown = NULL;
  uint32_t count = 0;
  double value;
  int ok = ask((HOSTED *)bridge, DAW_VST3_PARSE, q, 4 + len, &grown, &count) &&
           count == sizeof value;

  free(q);
  if (ok) {
    memcpy(&value, grown, sizeof value);
    *plain = plugin->steps[index] > 0
                 ? (float)floor(value * plugin->steps[index] + 0.5)
                 : (float)value;
  }

  free(grown);
  return ok;
}

int daw_vst3_bridge_pid(const DAW_BRIDGE *bridge) {
  return bridge ? daw_vst3_link_pid(((const HOSTED *)bridge)->link) : -1;
}
