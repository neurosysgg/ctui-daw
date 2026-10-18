#ifndef DAW_VST3PROTO_H
#define DAW_VST3PROTO_H

/* The bridge's control channel: a stream socket between the DAW and a
 * plugin's helper beside the shared block (bridge.h), for what isn't a
 * block -- the plugin's state, both ways, and its parameters' values. A message
 * is a kind and a length, then that many bytes; each request gets one reply.
 *
 * Messages of DAW_VST3_EV_CLOSED and past it are the helper's unasked
 * (its editor's doings): they may come before a reply, and are read
 * between requests too.
 *
 * A state is VST3's two: the component's and the controller's, as
 * "u32 length, bytes" twice (the controller's may be empty). */

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum {
  DAW_VST3_GET_STATE = 1, /* reply: the state */
  DAW_VST3_SET_STATE = 2, /* the state; reply: u32 1 taken, 0 not */
  /* reply: the controller's parameters as they stand, (u32 id, f64
   * normalized) each */
  DAW_VST3_GET_PARAMS = 3,
  /* u32 id, f64 normalized; reply: its text (UTF-8, empty: none) */
  DAW_VST3_TEXT = 4,
  /* u32 id, the text; reply: f64 normalized (empty: not one) */
  DAW_VST3_PARSE = 5,
  /* the plugin's editor (d6d): u32 1 shown (then the window's title,
   * UTF-8) or 0 closed; reply: u32 1 done, i32 width, i32 height, u32
   * the X window (1 or 0, then why, when it isn't) */
  DAW_VST3_SHOW_EDITOR = 6,
  DAW_VST3_REPLY = 100,
  /* the helper's own, between replies (a request's wait queues them) */
  DAW_VST3_EV_CLOSED = 200, /* the editor's window closed by the user */
  /* the controller's edits (IComponentHandler: its editor, a preset it
   * loaded): u32 id begun / f64 normalized set / ended -- a gesture */
  DAW_VST3_EV_BEGIN = 201,
  DAW_VST3_EV_PERFORM = 202, /* u32 id, f64 normalized */
  DAW_VST3_EV_END = 203,
  DAW_VST3_EV_RESTART = 204, /* u32 VST3's restart flags */
};

#define DAW_VST3_MSG_MAX (256u << 20) /* a state past 256 MB isn't one */

static inline int daw_vst3_io(int fd, void *buf, size_t n, int out) {
  char *p = buf;
  while (n) {
    ssize_t r = out ? send(fd, p, n, MSG_NOSIGNAL) : recv(fd, p, n, 0);
    if (r < 0 && errno == EINTR) {
      continue;
    }
    if (r <= 0) {
      return 0;
    }
    p += r;
    n -= (size_t)r;
  }
  return 1;
}

/* kind and two pieces (either may be NULL / 0) as one message */
static inline int daw_vst3_send(int fd, uint32_t kind, const void *a,
                                uint32_t alen, const void *b, uint32_t blen) {
  uint32_t head[2] = {kind, alen + blen};
  return daw_vst3_io(fd, head, sizeof head, 1) &&
         (!alen || daw_vst3_io(fd, (void *)a, alen, 1)) &&
         (!blen || daw_vst3_io(fd, (void *)b, blen, 1));
}

/* the next message (its bytes malloc'd, NUL-terminated past len), within
 * timeout_ms of silence (-1: none); 0 at the end, an error or a timeout */
static inline int daw_vst3_recv(int fd, uint32_t *kind, void **data,
                                uint32_t *len, int timeout_ms) {
  *data = NULL;
  struct pollfd p = {fd, POLLIN, 0};
  int r;
  while ((r = poll(&p, 1, timeout_ms)) < 0 && errno == EINTR) {
  }
  uint32_t head[2];
  if (r <= 0 || !daw_vst3_io(fd, head, sizeof head, 0) ||
      head[1] > DAW_VST3_MSG_MAX) {
    return 0;
  }
  char *d = malloc((size_t)head[1] + 1);
  if (!d || (head[1] && !daw_vst3_io(fd, d, head[1], 0))) {
    free(d);
    return 0;
  }
  d[head[1]] = 0;
  *kind = head[0];
  *data = d;
  *len = head[1];
  return 1;
}

#endif
