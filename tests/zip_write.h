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

static void put16(unsigned char **bytes, unsigned value) {
  (*bytes)[0] = (unsigned char)value;
  (*bytes)[1] = (unsigned char)(value >> 8);
  *bytes += 2;
}

static void put32(unsigned char **bytes, uint32_t value) {
  put16(bytes, value & 0xffff);
  put16(bytes, value >> 16);
}

static void put64(unsigned char **bytes, uint64_t value) {
  put32(bytes, (uint32_t)value);
  put32(bytes, (uint32_t)(value >> 32));
}

/* a zip of the members (zip64: every size and offset in the extra
 * fields, the end in zip64's records), a comment after; written to path */
static int zip_write(const char *path, const MEMBER *member, size_t count,
                     int zip64, const char *comment) {
  size_t cap = 1 << 20;
  unsigned char *buf = malloc(cap);
  unsigned char *bytes = buf;
  uint64_t offs[16];
  unsigned char *comp[16];
  size_t clen[16];

  for (size_t i = 0; i < count; i++) {
    comp[i] = (unsigned char *)member[i].data;
    clen[i] = member[i].len;

    if (member[i].deflate) {
      size_t z = 0;
      unsigned char *color =
          ctui_deflate_compress(member[i].data, member[i].len, &z);

      if (!color || z < 6) {
        /* declined (too big, empty): no zip */
        free(color);
        for (size_t j = 0; j < i; j++) {
          if (member[j].deflate) {
            free(comp[j]);
          }
        }

        free(buf);
        return 0;
      }

      comp[i] = malloc(z - 6);
      memcpy(comp[i], color + 2, z - 6); /* the raw stream: no zlib frame */
      clen[i] = z - 6;
      free(color);
    }

    offs[i] = (uint64_t)(bytes - buf);
    put32(&bytes, 0x04034b50);
    put16(&bytes, 20);
    put16(&bytes, 0);
    put16(&bytes, member[i].deflate ? 8 : 0);
    put32(&bytes, 0);
    put32(&bytes, daw_crc32(0, member[i].data, member[i].len));
    put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)clen[i]);
    put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)member[i].len);
    put16(&bytes, (unsigned)strlen(member[i].name));
    put16(&bytes, 0);
    memcpy(bytes, member[i].name, strlen(member[i].name));
    bytes += strlen(member[i].name);
    memcpy(bytes, comp[i], clen[i]);
    bytes += clen[i];
  }

  uint64_t cd = (uint64_t)(bytes - buf);
  for (size_t i = 0; i < count; i++) {
    put32(&bytes, 0x02014b50);
    put16(&bytes, 20);
    put16(&bytes, 20);
    put16(&bytes, 0);
    put16(&bytes, member[i].deflate ? 8 : 0);
    put32(&bytes, 0);
    put32(&bytes, daw_crc32(0, member[i].data, member[i].len));
    put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)clen[i]);
    put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)member[i].len);
    put16(&bytes, (unsigned)strlen(member[i].name));
    put16(&bytes, zip64 ? 28 : 0);
    put16(&bytes, 0);
    put16(&bytes, 0);
    put16(&bytes, 0);
    put32(&bytes, 0);
    put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)offs[i]);
    memcpy(bytes, member[i].name, strlen(member[i].name));
    bytes += strlen(member[i].name);

    if (zip64) {
      put16(&bytes, 1);
      put16(&bytes, 24);
      put64(&bytes, member[i].len);
      put64(&bytes, clen[i]);
      put64(&bytes, offs[i]);
    }

    if (member[i].deflate) {
      free(comp[i]);
    }
  }

  uint64_t cd_len = (uint64_t)(bytes - buf) - cd;
  if (zip64) {
    uint64_t rec = (uint64_t)(bytes - buf);
    put32(&bytes, 0x06064b50);
    put64(&bytes, 44);
    put16(&bytes, 45);
    put16(&bytes, 45);
    put32(&bytes, 0);
    put32(&bytes, 0);
    put64(&bytes, count);
    put64(&bytes, count);
    put64(&bytes, cd_len);
    put64(&bytes, cd);
    put32(&bytes, 0x07064b50);
    put32(&bytes, 0);
    put64(&bytes, rec);
    put32(&bytes, 1);
  }

  put32(&bytes, 0x06054b50);
  put16(&bytes, 0);
  put16(&bytes, 0);
  put16(&bytes, zip64 ? 0xffff : (unsigned)count);
  put16(&bytes, zip64 ? 0xffff : (unsigned)count);
  put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)cd_len);
  put32(&bytes, zip64 ? 0xffffffffu : (uint32_t)cd);
  put16(&bytes, (unsigned)strlen(comment));
  memcpy(bytes, comment, strlen(comment));
  bytes += strlen(comment);
  FILE *file = fopen(path, "wb");
  int ok = file &&
           fwrite(buf, 1, (size_t)(bytes - buf), file) == (size_t)(bytes - buf);

  if (file) {
    fclose(file);
  }

  free(buf);
  return ok;
}

#endif
