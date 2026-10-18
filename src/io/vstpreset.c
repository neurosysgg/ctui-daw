#define _POSIX_C_SOURCE 200809L

#include "vstpreset.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 48 /* "VST3", version, class id, the list's offset */
#define ENTRY 20  /* id, offset, size */

static uint64_t le(const unsigned char *p, int n) {
  uint64_t v = 0;
  for (int i = n - 1; i >= 0; i--) {
    v = v << 8 | p[i];
  }
  return v;
}

static void put(unsigned char *p, uint64_t v, int n) {
  for (int i = 0; i < n; i++) {
    p[i] = (unsigned char)(v >> (8 * i));
  }
}

/* chunk id's bytes in d (its offset and size), 0 if it has none or they
 * fall outside */
static int chunk(const unsigned char *d, size_t len, uint64_t list,
                 const char *id, uint64_t *off, uint64_t *size) {
  uint64_t n = le(d + list + 4, 4);
  if (n > (len - list - 8) / ENTRY) {
    return 0;
  }
  for (uint64_t i = 0; i < n; i++) {
    const unsigned char *e = d + list + 8 + i * ENTRY;
    uint64_t o = le(e + 4, 8), s = le(e + 12, 8);
    if (!memcmp(e, id, 4)) {
      if (o > len || s > len - o || s > UINT32_MAX) {
        return 0;
      }
      *off = o;
      *size = s;
      return 1;
    }
  }
  return 0;
}

int daw_vstpreset_read(const void *data, size_t len, char *cid, void **blob,
                       size_t *blen) {
  const unsigned char *d = data;
  if (len < HEADER || memcmp(d, "VST3", 4)) {
    return 0;
  }
  uint64_t list = le(d + 40, 8);
  if (list > len || len - list < 8 || memcmp(d + list, "List", 4)) {
    return 0;
  }
  uint64_t co, cs, to = 0, ts = 0;
  if (!chunk(d, len, list, "Comp", &co, &cs)) {
    return 0;
  }
  if (!chunk(d, len, list, "Cont", &to, &ts)) {
    ts = 0;
  }
  if (cs + ts > UINT32_MAX - 8) {
    return 0;
  }
  unsigned char *b = malloc(8 + cs + ts);
  if (!b) {
    return 0;
  }
  put(b, cs, 4);
  memcpy(b + 4, d + co, cs);
  put(b + 4 + cs, ts, 4);
  if (ts) {
    memcpy(b + 8 + cs, d + to, ts);
  }
  if (cid) {
    memcpy(cid, d + 8, 32);
    cid[32] = 0;
  }
  *blob = b;
  *blen = 8 + cs + ts;
  return 1;
}

void *daw_vstpreset_make(const char *cid, const void *blob, size_t blen,
                         size_t *len) {
  const unsigned char *s = blob;
  if (blen < 8) {
    return NULL;
  }
  uint64_t cs = le(s, 4);
  if (cs > blen - 8 || le(s + 4 + cs, 4) != blen - 8 - cs) {
    return NULL;
  }
  uint64_t ts = blen - 8 - cs;
  const int n = ts ? 2 : 1;
  size_t total = HEADER + cs + ts + 8 + (size_t)n * ENTRY;
  unsigned char *d = calloc(1, total);
  if (!d) {
    return NULL;
  }
  memcpy(d, "VST3", 4);
  put(d + 4, 1, 4);
  memset(d + 8, '0', 32);
  memcpy(d + 8, cid, strnlen(cid, 32));
  memcpy(d + HEADER, s + 4, cs);
  memcpy(d + HEADER + cs, s + 8 + cs, ts);
  unsigned char *l = d + HEADER + cs + ts;
  put(d + 40, HEADER + cs + ts, 8);
  memcpy(l, "List", 4);
  put(l + 4, (uint64_t)n, 4);
  memcpy(l + 8, "Comp", 4);
  put(l + 12, HEADER, 8);
  put(l + 20, cs, 8);
  if (ts) {
    memcpy(l + 28, "Cont", 4);
    put(l + 32, HEADER + cs, 8);
    put(l + 40, ts, 8);
  }
  *len = total;
  return d;
}
