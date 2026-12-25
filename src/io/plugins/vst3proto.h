#ifndef DAW_VST3PROTO_H
#define DAW_VST3PROTO_H

/* The control channel's framing (its messages: vst3proto_kinds.h), on a
 * socket or a pipe each way (a helper under wine: io/plugins/wine.h). */

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "vst3proto_kinds.h"

/* `len` bytes written or read whole: a socket's with send / recv (no
 * SIGPIPE), a pipe's with write / read (the wine bridge's: its opener
 * ignores SIGPIPE) */
static inline int daw_vst3_io(int fd, void *buf, size_t len, int out) {
  char *cur = buf;
  while (len) {
    ssize_t sent =
        out ? send(fd, cur, len, MSG_NOSIGNAL) : recv(fd, cur, len, 0);
    if (sent < 0 && errno == ENOTSOCK) {
      sent = out ? write(fd, cur, len) : read(fd, cur, len);
    }

    if (sent < 0 && errno == EINTR) {
      continue;
    }

    if (sent <= 0) {
      return 0;
    }

    cur += sent;
    len -= (size_t)sent;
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
 * timeout_ms of silence (-1: none); 0 at the end, an error or a timeout, -1 a
 * header past the limit: its body unread, the channel's out of step for good */
static inline int daw_vst3_recv(int fd, uint32_t *kind, void **data,
                                uint32_t *len, int timeout_ms) {
  *data = NULL;
  struct pollfd poll_fd = {fd, POLLIN, 0};
  int got;

  while ((got = poll(&poll_fd, 1, timeout_ms)) < 0 && errno == EINTR) {
  }

  uint32_t head[2];
  if (got <= 0 || !daw_vst3_io(fd, head, sizeof head, 0)) {
    return 0;
  }

  if (head[1] > DAW_VST3_MSG_MAX) {
    return -1;
  }

  char *buf = malloc((size_t)head[1] + 1);
  if (!buf || (head[1] && !daw_vst3_io(fd, buf, head[1], 0))) {
    free(buf);
    return 0;
  }

  buf[head[1]] = 0;
  *kind = head[0];
  *data = buf;
  *len = head[1];

  return 1;
}

#endif
