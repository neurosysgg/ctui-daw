#define _DEFAULT_SOURCE /* pread */

#include "zip.h"

#include "core/deflate.h"

#include "os/os.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EOCD_SIG 0x06054b50u
#define EOCD64_SIG 0x06064b50u
#define LOC64_SIG 0x07064b50u
#define CEN_SIG 0x02014b50u
#define LOC_SIG 0x04034b50u
#define EOCD_LEN 22
#define TAIL_MAX (65535 + EOCD_LEN)
/* a directory past this many bytes or members is refused (a project's
 * is a few KB) */
#define CD_MAX (64u << 20)
#define MEMBERS_MAX 1000000u
/* a deflated member is inflated whole: at most this */
#define INFLATE_MAX ((uint64_t)4 << 30)
#define COPY_CHUNK (1u << 20)

static uint16_t le16(const unsigned char *p) {
  return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const unsigned char *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

static uint64_t le64(const unsigned char *p) {
  return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

uint32_t daw_crc32(uint32_t crc, const unsigned char *p, size_t n) {
  static uint32_t table[256];
  if (!table[1]) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) {
        c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
      }
      table[i] = c;
    }
  }
  crc = ~crc;
  for (size_t i = 0; i < n; i++) {
    crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
  }
  return ~crc;
}

/* --- the directory ------------------------------------------------------ */

int daw_zip_locate(const unsigned char *tail, size_t tail_len, uint64_t tail_at,
                   uint64_t *cd_at, uint64_t *cd_len, char *err,
                   size_t errlen) {
  if (tail_len < EOCD_LEN) {
    snprintf(err, errlen, "not a zip file (too short)");
    return 0;
  }
  /* the end record, the last one whose comment reaches the end exactly */
  size_t at = tail_len - EOCD_LEN + 1;
  while (at-- > 0) {
    if (le32(tail + at) == EOCD_SIG &&
        at + EOCD_LEN + le16(tail + at + 20) == tail_len) {
      break;
    }
  }
  if (at == (size_t)-1) {
    snprintf(err, errlen, "not a zip file (no end record)");
    return 0;
  }
  const unsigned char *e = tail + at;
  if (le16(e + 4) != 0 || le16(e + 6) != 0) {
    snprintf(err, errlen, "a zip spanning several files");
    return 0;
  }
  *cd_len = le32(e + 12);
  *cd_at = le32(e + 16);
  if (le32(e + 12) == 0xffffffffu || le32(e + 16) == 0xffffffffu ||
      le16(e + 10) == 0xffff) {
    /* zip64: a locator just before, naming the zip64 end record -- which
     * must be in the tail read too (it sits right before the locator) */
    if (at < 20 || le32(e - 20) != LOC64_SIG) {
      snprintf(err, errlen, "a zip64 end record without its locator");
      return 0;
    }
    uint64_t rec = le64(e - 20 + 8);
    if (rec < tail_at || rec - tail_at + 56 > at - 20) {
      snprintf(err, errlen, "a zip64 end record out of place");
      return 0;
    }
    const unsigned char *r = tail + (rec - tail_at);
    if (le32(r) != EOCD64_SIG) {
      snprintf(err, errlen, "a broken zip64 end record");
      return 0;
    }
    *cd_len = le64(r + 40);
    *cd_at = le64(r + 48);
  }
  return 1;
}

/* a member's zip64 extra field: the sizes and offset its 32-bit fields
 * marked 0xffffffff, in that order */
static int zip64_extra(const unsigned char *x, size_t n, DAW_ZIP_ENTRY *e,
                       int need_u, int need_c, int need_o) {
  while (n >= 4) {
    uint16_t id = le16(x), len = le16(x + 2);
    if ((size_t)len + 4 > n) {
      return 0;
    }
    if (id == 0x0001) {
      const unsigned char *p = x + 4;
      size_t left = len;
      uint64_t *v[3] = {need_u ? &e->usize : NULL, need_c ? &e->csize : NULL,
                        need_o ? &e->local : NULL};
      for (int k = 0; k < 3; k++) {
        if (!v[k]) {
          continue;
        }
        if (left < 8) {
          return 0;
        }
        *v[k] = le64(p);
        p += 8;
        left -= 8;
      }
      return 1;
    }
    x += 4 + len;
    n -= 4 + (size_t)len;
  }
  return !need_u && !need_c && !need_o;
}

int daw_zip_directory(DAW_ZIP *z, const unsigned char *cd, size_t cd_len,
                      char *err, size_t errlen) {
  size_t cap = 0;
  z->e = NULL;
  z->n = 0;
  for (size_t at = 0; at < cd_len;) {
    if (cd_len - at < 46 || le32(cd + at) != CEN_SIG) {
      snprintf(err, errlen, "a broken zip directory");
      goto fail;
    }
    const unsigned char *c = cd + at;
    size_t nlen = le16(c + 28), xlen = le16(c + 30), clen = le16(c + 32);
    if (46 + nlen + xlen + clen > cd_len - at) {
      snprintf(err, errlen, "a broken zip directory");
      goto fail;
    }
    if (z->n == MEMBERS_MAX) {
      snprintf(err, errlen, "too many members in the zip");
      goto fail;
    }
    if (z->n == cap) {
      cap = cap ? cap * 2 : 16;
      DAW_ZIP_ENTRY *g = realloc(z->e, cap * sizeof *g);
      if (!g) {
        snprintf(err, errlen, "out of memory");
        goto fail;
      }
      z->e = g;
    }
    DAW_ZIP_ENTRY *e = &z->e[z->n];
    memset(e, 0, sizeof *e);
    e->method = le16(c + 10);
    e->crc = le32(c + 16);
    e->csize = le32(c + 20);
    e->usize = le32(c + 24);
    e->local = le32(c + 42);
    if (!zip64_extra(c + 46 + nlen, xlen, e, e->usize == 0xffffffffu,
                     e->csize == 0xffffffffu, e->local == 0xffffffffu)) {
      snprintf(err, errlen, "a broken zip64 member");
      goto fail;
    }
    e->name = malloc(nlen + 1);
    if (!e->name) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }
    memcpy(e->name, c + 46, nlen);
    e->name[nlen] = '\0';
    z->n++;
    at += 46 + nlen + xlen + clen;
  }
  return 1;
fail:
  for (size_t i = 0; i < z->n; i++) {
    free(z->e[i].name);
  }
  free(z->e);
  z->e = NULL;
  z->n = 0;
  return 0;
}

/* n bytes at offset at, from the file or the bytes in memory */
static int read_at(const DAW_ZIP *z, void *buf, size_t n, uint64_t at) {
  if (z->mem) {
    if (at > z->size || n > z->size - at) {
      return 0;
    }
    memcpy(buf, z->mem + at, n);
    return 1;
  }
  unsigned char *p = buf;
  while (n) {
    const long r = daw_os_pread(z->fd, p, n, (int64_t)at);
    if (r < 0 && errno == EINTR) {
      continue;
    }
    if (r <= 0) {
      return 0;
    }
    p += r;
    n -= (size_t)r;
    at += (uint64_t)r;
  }
  return 1;
}

/* z's directory read from its end (z->size bytes); 0 with err, z closed */
static int directory(DAW_ZIP *z, char *err, size_t errlen) {
  /* the tail: the end record and its comment, and room for zip64's
   * record (56) and locator (20) before it */
  size_t tail_len = z->size < TAIL_MAX + 76 ? (size_t)z->size : TAIL_MAX + 76;
  uint64_t tail_at = z->size - tail_len, cd_at, cd_len;
  unsigned char *tail = malloc(tail_len ? tail_len : 1), *cd = NULL;
  int ok =
      tail && read_at(z, tail, tail_len, tail_at) &&
      daw_zip_locate(tail, tail_len, tail_at, &cd_at, &cd_len, err, errlen);
  if (!tail) {
    snprintf(err, errlen, "out of memory");
  }
  if (ok && (cd_len > CD_MAX || cd_at > z->size || cd_len > z->size - cd_at)) {
    snprintf(err, errlen, "a zip directory out of place");
    ok = 0;
  }
  if (ok) {
    cd = malloc(cd_len ? (size_t)cd_len : 1);
    ok = cd && read_at(z, cd, (size_t)cd_len, cd_at) &&
         daw_zip_directory(z, cd, (size_t)cd_len, err, errlen);
    if (!cd) {
      snprintf(err, errlen, "out of memory");
    }
  }
  free(tail);
  free(cd);
  if (!ok) {
    daw_zip_close(z);
  }
  return ok;
}

int daw_zip_open(DAW_ZIP *z, const char *path, char *err, size_t errlen) {
  memset(z, 0, sizeof *z);
  z->fd = open(path, O_RDONLY | DAW_O_CLOEXEC);
  struct stat st;
  if (z->fd < 0 || fstat(z->fd, &st) != 0) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    if (z->fd >= 0) {
      close(z->fd);
    }
    z->fd = -1;
    return 0;
  }
  z->size = (uint64_t)st.st_size;
  return directory(z, err, errlen);
}

int daw_zip_open_mem(DAW_ZIP *z, const void *data, size_t n, char *err,
                     size_t errlen) {
  memset(z, 0, sizeof *z);
  z->fd = -1;
  z->mem = data;
  z->size = n;
  return directory(z, err, errlen);
}

void daw_zip_close(DAW_ZIP *z) {
  for (size_t i = 0; i < z->n; i++) {
    free(z->e[i].name);
  }
  free(z->e);
  if (z->fd >= 0) {
    close(z->fd);
  }
  memset(z, 0, sizeof *z);
  z->fd = -1;
}

const DAW_ZIP_ENTRY *daw_zip_find(const DAW_ZIP *z, const char *name) {
  for (size_t i = 0; i < z->n; i++) {
    if (strcmp(z->e[i].name, name) == 0) {
      return &z->e[i];
    }
  }
  return NULL;
}

/* --- a member's bytes --------------------------------------------------- */

/* where e's data starts (past its local header); 0 with err */
static int data_at(const DAW_ZIP *z, const DAW_ZIP_ENTRY *e, uint64_t *at,
                   char *err, size_t errlen) {
  unsigned char h[30];
  if (e->local > z->size || z->size - e->local < 30 ||
      !read_at(z, h, 30, e->local) || le32(h) != LOC_SIG) {
    snprintf(err, errlen, "%s: a broken local header", e->name);
    return 0;
  }
  if (le16(h + 6) & 1) {
    snprintf(err, errlen, "%s: encrypted", e->name);
    return 0;
  }
  *at = e->local + 30 + le16(h + 26) + le16(h + 28);
  if (*at > z->size || e->csize > z->size - *at) {
    snprintf(err, errlen, "%s: past the end of the zip", e->name);
    return 0;
  }
  if (e->method != 0 && e->method != 8) {
    snprintf(err, errlen, "%s: compressed with method %u", e->name,
             (unsigned)e->method);
    return 0;
  }
  if (e->method == 0 && e->csize != e->usize) {
    snprintf(err, errlen, "%s: a stored member of two sizes", e->name);
    return 0;
  }
  return 1;
}

/* e's bytes whole into out (e->usize long); 0 with err */
static int member(const DAW_ZIP *z, const DAW_ZIP_ENTRY *e, unsigned char *out,
                  char *err, size_t errlen) {
  uint64_t at;
  if (!data_at(z, e, &at, err, errlen)) {
    return 0;
  }
  if (e->method == 0) {
    if (!read_at(z, out, (size_t)e->usize, at)) {
      snprintf(err, errlen, "%s: a short read", e->name);
      return 0;
    }
  } else {
    unsigned char *in = malloc(e->csize ? (size_t)e->csize : 1);
    const char *why =
        !in                                     ? "out of memory"
        : !read_at(z, in, (size_t)e->csize, at) ? "a short read"
        : ctui_inflate_raw(in, (size_t)e->csize, out, (size_t)e->usize) != 0
            ? "a broken deflate stream"
            : NULL;
    free(in);
    if (why) {
      snprintf(err, errlen, "%s: %s", e->name, why);
      return 0;
    }
  }
  if (daw_crc32(0, out, (size_t)e->usize) != e->crc) {
    snprintf(err, errlen, "%s: its CRC doesn't match", e->name);
    return 0;
  }
  return 1;
}

char *daw_zip_read(const DAW_ZIP *z, const DAW_ZIP_ENTRY *e, uint64_t max,
                   size_t *n, char *err, size_t errlen) {
  if (e->usize > max || e->usize >= SIZE_MAX) {
    snprintf(err, errlen, "%s: too big (%llu bytes)", e->name,
             (unsigned long long)e->usize);
    return NULL;
  }
  char *out = malloc((size_t)e->usize + 1);
  if (!out) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  if (!member(z, e, (unsigned char *)out, err, errlen)) {
    free(out);
    return NULL;
  }
  out[e->usize] = '\0';
  *n = (size_t)e->usize;
  return out;
}

int daw_zip_extract(const DAW_ZIP *z, const DAW_ZIP_ENTRY *e, const char *path,
                    char *err, size_t errlen) {
  char tmp[4096];
  if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
    snprintf(err, errlen, "%s: the path is too long", path);
    return 0;
  }
  uint64_t at;
  if (!data_at(z, e, &at, err, errlen)) {
    return 0;
  }
  if (e->method == 8 && e->usize > INFLATE_MAX) {
    snprintf(err, errlen, "%s: too big to inflate (%llu bytes)", e->name,
             (unsigned long long)e->usize);
    return 0;
  }
  FILE *f = fopen(tmp, "wb");
  if (!f) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    return 0;
  }
  int ok = 1;
  if (e->method == 0) {
    unsigned char *buf = malloc(COPY_CHUNK);
    uint32_t crc = 0;
    int got = buf != NULL;
    ok = got;
    for (uint64_t done = 0; ok && done < e->usize;) {
      size_t k =
          e->usize - done < COPY_CHUNK ? (size_t)(e->usize - done) : COPY_CHUNK;
      ok = read_at(z, buf, k, at + done) && fwrite(buf, 1, k, f) == k;
      if (ok) {
        crc = daw_crc32(crc, buf, k);
      }
      done += k;
    }
    free(buf);
    if (!ok) {
      snprintf(err, errlen, "%s: %s", e->name,
               got ? "a short read or write" : "out of memory");
    } else if (crc != e->crc) {
      snprintf(err, errlen, "%s: its CRC doesn't match", e->name);
      ok = 0;
    }
  } else {
    unsigned char *out = malloc(e->usize ? (size_t)e->usize : 1);
    if (!out) {
      snprintf(err, errlen, "out of memory");
      ok = 0;
    } else if (!member(z, e, out, err, errlen)) {
      ok = 0;
    } else if (fwrite(out, 1, (size_t)e->usize, f) != e->usize) {
      snprintf(err, errlen, "%s: a short write", tmp);
      ok = 0;
    }
    free(out);
  }
  if (fclose(f) != 0 && ok) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    ok = 0;
  }
  if (ok && daw_os_rename(tmp, path) != 0) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    ok = 0;
  }
  if (!ok) {
    unlink(tmp);
  }
  return ok;
}
