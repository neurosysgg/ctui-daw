#define _POSIX_C_SOURCE 200809L

#include "vstpreset.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 48 /* "VST3", version, class id, the list's offset */
#define ENTRY 20  /* id, offset, size */

static uint64_t le(const unsigned char *bytes, int len) {
  uint64_t value = 0;
  for (int i = len - 1; i >= 0; i--) {
    value = value << 8 | bytes[i];
  }

  return value;
}

static void put(unsigned char *bytes, uint64_t value, int count) {
  for (int i = 0; i < count; i++) {
    bytes[i] = (unsigned char)(value >> (8 * i));
  }
}

/* chunk id's bytes in `data` (its offset and size), 0 if it has none or they
 * fall outside */
static int chunk(const unsigned char *data, size_t len, uint64_t list,
                 const char *id, uint64_t *off, uint64_t *size) {
  uint64_t count = le(data + list + 4, 4);
  if (count > (len - list - 8) / ENTRY) {
    return 0;
  }

  for (uint64_t i = 0; i < count; i++) {
    const unsigned char *end = data + list + 8 + i * ENTRY;
    uint64_t offset = le(end + 4, 8);
    uint64_t s = le(end + 12, 8);

    if (!memcmp(end, id, 4)) {
      if (offset > len || s > len - offset || s > UINT32_MAX) {
        return 0;
      }

      *off = offset;
      *size = s;
      return 1;
    }
  }

  return 0;
}

int daw_vstpreset_read(const void *data, size_t len, char *cid, void **blob,
                       size_t *blen) {
  const unsigned char *bytes = data;
  if (len < HEADER || memcmp(bytes, "VST3", 4)) {
    return 0;
  }

  uint64_t list = le(bytes + 40, 8);
  if (list > len || len - list < 8 || memcmp(bytes + list, "List", 4)) {
    return 0;
  }

  uint64_t co;
  uint64_t cs;
  uint64_t to = 0;
  uint64_t ts = 0;

  if (!chunk(bytes, len, list, "Comp", &co, &cs)) {
    return 0;
  }

  if (!chunk(bytes, len, list, "Cont", &to, &ts)) {
    ts = 0;
  }

  if (cs + ts > UINT32_MAX - 8) {
    return 0;
  }

  unsigned char *buf = malloc(8 + cs + ts);
  if (!buf) {
    return 0;
  }

  put(buf, cs, 4);
  memcpy(buf + 4, bytes + co, cs);
  put(buf + 4 + cs, ts, 4);

  if (ts) {
    memcpy(buf + 8 + cs, bytes + to, ts);
  }

  if (cid) {
    memcpy(cid, bytes + 8, 32);
    cid[32] = 0;
  }

  *blob = buf;
  *blen = 8 + cs + ts;
  return 1;
}

void *daw_vstpreset_make(const char *cid, const void *blob, size_t blen,
                         size_t *len) {
  const unsigned char *bytes = blob;
  if (blen < 8) {
    return NULL;
  }

  uint64_t cs = le(bytes, 4);
  if (cs > blen - 8 || le(bytes + 4 + cs, 4) != blen - 8 - cs) {
    return NULL;
  }

  uint64_t ts = blen - 8 - cs;
  const int count = ts ? 2 : 1;
  size_t total = HEADER + cs + ts + 8 + (size_t)count * ENTRY;
  unsigned char *data = calloc(1, total);

  if (!data) {
    return NULL;
  }

  memcpy(data, "VST3", 4);
  put(data + 4, 1, 4);
  memset(data + 8, '0', 32);
  memcpy(data + 8, cid, strnlen(cid, 32));
  memcpy(data + HEADER, bytes + 4, cs);
  memcpy(data + HEADER + cs, bytes + 8 + cs, ts);
  unsigned char *l = data + HEADER + cs + ts;

  put(data + 40, HEADER + cs + ts, 8);
  memcpy(l, "List", 4);
  put(l + 4, (uint64_t)count, 4);
  memcpy(l + 8, "Comp", 4);
  put(l + 12, HEADER, 8);
  put(l + 20, cs, 8);

  if (ts) {
    memcpy(l + 28, "Cont", 4);
    put(l + 32, HEADER + cs, 8);
    put(l + 40, ts, 8);
  }

  *len = total;
  return data;
}
