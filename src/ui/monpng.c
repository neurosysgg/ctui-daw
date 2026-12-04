/* A picture as a PNG with nothing compressed: ctui's writer DEFLATEs up to
 * ~362 x 362 px, 3 ms for a monitor's picture, each of them replaced thirty
 * times a second and read straight back off a tmpfs. Stored blocks and
 * no filter are 0.1 ms. */

#include "monitor_internal.h"

#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* slice-by-8: most of the writer's time */
static uint32_t CRC[8][256];

static void crc_tables(void) {
  if (CRC[0][1]) {
    return;
  }
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++) {
      c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    CRC[0][i] = c;
  }
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = CRC[0][i];
    for (int t = 1; t < 8; t++) {
      c = CRC[0][c & 255] ^ (c >> 8);
      CRC[t][i] = c;
    }
  }
}

uint32_t daw_mon_crc32(uint32_t crc, const void *data, size_t n) {
  const unsigned char *p = data;
  crc_tables();
  crc = ~crc;
  for (; n >= 8; n -= 8, p += 8) {
    const uint32_t a = crc ^ ((uint32_t)p[0] | (uint32_t)p[1] << 8 |
                              (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    crc = CRC[7][a & 255] ^ CRC[6][(a >> 8) & 255] ^ CRC[5][(a >> 16) & 255] ^
          CRC[4][a >> 24] ^ CRC[3][p[4]] ^ CRC[2][p[5]] ^ CRC[1][p[6]] ^
          CRC[0][p[7]];
  }
  while (n--) {
    crc = CRC[0][(crc ^ *p++) & 255] ^ (crc >> 8);
  }
  return ~crc;
}

static void be32(unsigned char *p, uint32_t v) {
  p[0] = (unsigned char)(v >> 24);
  p[1] = (unsigned char)(v >> 16);
  p[2] = (unsigned char)(v >> 8);
  p[3] = (unsigned char)v;
}

/* the chunk's type and body at out + 8 already: its length and CRC round
 * them; the bytes it takes in all */
static size_t chunk(unsigned char *out, const char *type, size_t body) {
  be32(out, (uint32_t)body);
  memcpy(out + 4, type, 4);
  be32(out + 8 + body, daw_mon_crc32(0, out + 4, 4 + body));
  return 12 + body;
}

size_t daw_mon_png_size(int w, int h) {
  const size_t raw = ((size_t)w * 4 + 1) * (size_t)h;
  const size_t blocks = raw / 65535 + 1;
  return 8 + 25 + (12 + 2 + raw + 5 * blocks + 4) + 12;
}

size_t daw_mon_png(const unsigned char *rgba, int w, int h,
                   unsigned char *out) {
  static const unsigned char SIG[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  memcpy(out, SIG, 8);
  size_t at = 8;
  be32(out + at + 8, (uint32_t)w);
  be32(out + at + 12, (uint32_t)h);
  memcpy(out + at + 16, "\x08\x06\x00\x00\x00", 5); /* 8-bit RGBA */
  at += chunk(out + at, "IHDR", 13);

  const size_t stride = (size_t)w * 4 + 1, raw = stride * (size_t)h;
  unsigned char *z = out + at + 8;
  size_t zn = 0, left = raw;
  z[zn++] = 0x78;
  z[zn++] = 0x01;
  uint32_t s1 = 1, s2 = 0; /* adler32, its two halves */
  size_t in = 0;           /* bytes of raw so far */
  while (left) {
    const size_t n = left < 65535 ? left : 65535;
    z[zn++] = left == n;
    z[zn++] = (unsigned char)n;
    z[zn++] = (unsigned char)(n >> 8);
    z[zn++] = (unsigned char)~n;
    z[zn++] = (unsigned char)(~n >> 8);
    for (size_t i = 0; i < n; i++, in++) {
      const size_t col = in % stride;
      const unsigned char b =
          col ? rgba[(in / stride) * ((size_t)w * 4) + col - 1] : 0;
      z[zn++] = b;
      s1 += b;
      s2 += s1;
      if ((in & 4095) == 4095) {
        s1 %= 65521;
        s2 %= 65521;
      }
    }
    left -= n;
  }
  be32(z + zn, (s2 % 65521) << 16 | (s1 % 65521));
  zn += 4;
  at += chunk(out + at, "IDAT", zn);
  at += chunk(out + at, "IEND", 0);
  return at;
}

int daw_mon_png_write(const char *path, const unsigned char *rgba, int w,
                      int h) {
  const size_t cap = daw_mon_png_size(w, h);
  unsigned char *b = malloc(cap);
  if (!b) {
    return -1;
  }
  const size_t n = daw_mon_png(rgba, w, h, b);
  char tmp[4200];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  int r = -1;
  if (f) {
    r = fwrite(b, 1, n, f) == n ? 0 : -1;
    r = fclose(f) == 0 ? r : -1;
    r = r == 0 ? daw_os_rename(tmp, path) : r;
  }
  free(b);
  return r;
}
