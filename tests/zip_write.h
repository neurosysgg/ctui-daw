#ifndef DAW_ZIP_WRITE_H
#define DAW_ZIP_WRITE_H

/* A zip written for the suites (dawproject_test's, plugins_test's
 * .dawproject): members stored or deflated (ctui's deflate), zip64 if
 * asked. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/deflate.h"
#include "import/zip.h"

typedef struct {
  const char *name;
  const unsigned char *data;
  size_t len;
  int deflate;
} MEMBER;

static void put16(unsigned char **p, unsigned v) {
  (*p)[0] = (unsigned char)v;
  (*p)[1] = (unsigned char)(v >> 8);
  *p += 2;
}

static void put32(unsigned char **p, uint32_t v) {
  put16(p, v & 0xffff);
  put16(p, v >> 16);
}

static void put64(unsigned char **p, uint64_t v) {
  put32(p, (uint32_t)v);
  put32(p, (uint32_t)(v >> 32));
}

/* a zip of the members (zip64: every size and offset in the extra
 * fields, the end in zip64's records), a comment after; written to path */
static int zip_write(const char *path, const MEMBER *m, size_t n, int zip64,
                     const char *comment) {
  size_t cap = 1 << 20;
  unsigned char *buf = malloc(cap), *p = buf;
  uint64_t offs[16];
  unsigned char *comp[16];
  size_t clen[16];
  for (size_t i = 0; i < n; i++) {
    comp[i] = (unsigned char *)m[i].data;
    clen[i] = m[i].len;
    if (m[i].deflate) {
      size_t z = 0;
      unsigned char *c = ctui_deflate_compress(m[i].data, m[i].len, &z);
      if (!c || z < 6) { /* declined (too big, empty): no zip */
        free(c);
        for (size_t j = 0; j < i; j++) {
          if (m[j].deflate) {
            free(comp[j]);
          }
        }
        free(buf);
        return 0;
      }
      comp[i] = malloc(z - 6);
      memcpy(comp[i], c + 2, z - 6); /* the raw stream: no zlib frame */
      clen[i] = z - 6;
      free(c);
    }
    offs[i] = (uint64_t)(p - buf);
    put32(&p, 0x04034b50);
    put16(&p, 20);
    put16(&p, 0);
    put16(&p, m[i].deflate ? 8 : 0);
    put32(&p, 0);
    put32(&p, daw_crc32(0, m[i].data, m[i].len));
    put32(&p, zip64 ? 0xffffffffu : (uint32_t)clen[i]);
    put32(&p, zip64 ? 0xffffffffu : (uint32_t)m[i].len);
    put16(&p, (unsigned)strlen(m[i].name));
    put16(&p, 0);
    memcpy(p, m[i].name, strlen(m[i].name));
    p += strlen(m[i].name);
    memcpy(p, comp[i], clen[i]);
    p += clen[i];
  }
  uint64_t cd = (uint64_t)(p - buf);
  for (size_t i = 0; i < n; i++) {
    put32(&p, 0x02014b50);
    put16(&p, 20);
    put16(&p, 20);
    put16(&p, 0);
    put16(&p, m[i].deflate ? 8 : 0);
    put32(&p, 0);
    put32(&p, daw_crc32(0, m[i].data, m[i].len));
    put32(&p, zip64 ? 0xffffffffu : (uint32_t)clen[i]);
    put32(&p, zip64 ? 0xffffffffu : (uint32_t)m[i].len);
    put16(&p, (unsigned)strlen(m[i].name));
    put16(&p, zip64 ? 28 : 0);
    put16(&p, 0);
    put16(&p, 0);
    put16(&p, 0);
    put32(&p, 0);
    put32(&p, zip64 ? 0xffffffffu : (uint32_t)offs[i]);
    memcpy(p, m[i].name, strlen(m[i].name));
    p += strlen(m[i].name);
    if (zip64) {
      put16(&p, 1);
      put16(&p, 24);
      put64(&p, m[i].len);
      put64(&p, clen[i]);
      put64(&p, offs[i]);
    }
    if (m[i].deflate) {
      free(comp[i]);
    }
  }
  uint64_t cd_len = (uint64_t)(p - buf) - cd;
  if (zip64) {
    uint64_t rec = (uint64_t)(p - buf);
    put32(&p, 0x06064b50);
    put64(&p, 44);
    put16(&p, 45);
    put16(&p, 45);
    put32(&p, 0);
    put32(&p, 0);
    put64(&p, n);
    put64(&p, n);
    put64(&p, cd_len);
    put64(&p, cd);
    put32(&p, 0x07064b50);
    put32(&p, 0);
    put64(&p, rec);
    put32(&p, 1);
  }
  put32(&p, 0x06054b50);
  put16(&p, 0);
  put16(&p, 0);
  put16(&p, zip64 ? 0xffff : (unsigned)n);
  put16(&p, zip64 ? 0xffff : (unsigned)n);
  put32(&p, zip64 ? 0xffffffffu : (uint32_t)cd_len);
  put32(&p, zip64 ? 0xffffffffu : (uint32_t)cd);
  put16(&p, (unsigned)strlen(comment));
  memcpy(p, comment, strlen(comment));
  p += strlen(comment);
  FILE *f = fopen(path, "wb");
  int ok = f && fwrite(buf, 1, (size_t)(p - buf), f) == (size_t)(p - buf);
  if (f) {
    fclose(f);
  }
  free(buf);
  return ok;
}

#endif
