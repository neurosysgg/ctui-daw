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

static uint16_t le16(const unsigned char *bytes) {
  return (uint16_t)(bytes[0] | bytes[1] << 8);
}

static uint32_t le32(const unsigned char *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t le64(const unsigned char *bytes) {
  return (uint64_t)le32(bytes) | (uint64_t)le32(bytes + 4) << 32;
}

uint32_t daw_crc32(uint32_t crc, const unsigned char *bytes, size_t len) {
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
  for (size_t i = 0; i < len; i++) {
    crc = table[(crc ^ bytes[i]) & 0xff] ^ (crc >> 8);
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

  const unsigned char *end = tail + at;
  if (le16(end + 4) != 0 || le16(end + 6) != 0) {
    snprintf(err, errlen, "a zip spanning several files");
    return 0;
  }

  *cd_len = le32(end + 12);
  *cd_at = le32(end + 16);

  if (le32(end + 12) == 0xffffffffu || le32(end + 16) == 0xffffffffu ||
      le16(end + 10) == 0xffff) {
    /* zip64: a locator just before, naming the zip64 end record -- which
     * must be in the tail read too (it sits right before the locator) */
    if (at < 20 || le32(end - 20) != LOC64_SIG) {
      snprintf(err, errlen, "a zip64 end record without its locator");
      return 0;
    }

    uint64_t rec = le64(end - 20 + 8);
    if (rec < tail_at || rec - tail_at + 56 > at - 20) {
      snprintf(err, errlen, "a zip64 end record out of place");
      return 0;
    }

    const unsigned char *bytes = tail + (rec - tail_at);
    if (le32(bytes) != EOCD64_SIG) {
      snprintf(err, errlen, "a broken zip64 end record");
      return 0;
    }

    *cd_len = le64(bytes + 40);
    *cd_at = le64(bytes + 48);
  }

  return 1;
}

/* a member's zip64 extra field: the sizes and offset its 32-bit fields
 * marked 0xffffffff, in that order */
static int zip64_extra(const unsigned char *x, size_t byte_len,
                       DAW_ZIP_ENTRY *entry, int need_u, int need_c,
                       int need_o) {
  while (byte_len >= 4) {
    uint16_t id = le16(x);
    uint16_t len = le16(x + 2);

    if ((size_t)len + 4 > byte_len) {
      return 0;
    }

    if (id == 0x0001) {
      const unsigned char *bytes = x + 4;
      size_t left = len;
      uint64_t *values[3] = {need_u ? &entry->usize : NULL,
                             need_c ? &entry->csize : NULL,
                             need_o ? &entry->local : NULL};

      for (int k = 0; k < 3; k++) {
        if (!values[k]) {
          continue;
        }

        if (left < 8) {
          return 0;
        }

        *values[k] = le64(bytes);
        bytes += 8;
        left -= 8;
      }

      return 1;
    }

    x += 4 + len;
    byte_len -= 4 + (size_t)len;
  }

  return !need_u && !need_c && !need_o;
}

int daw_zip_directory(DAW_ZIP *zip, const unsigned char *cd, size_t cd_len,
                      char *err, size_t errlen) {
  size_t cap = 0;
  zip->e = NULL;
  zip->n = 0;

  for (size_t at = 0; at < cd_len;) {
    if (cd_len - at < 46 || le32(cd + at) != CEN_SIG) {
      snprintf(err, errlen, "a broken zip directory");
      goto fail;
    }

    const unsigned char *color = cd + at;
    size_t nlen = le16(color + 28);
    size_t xlen = le16(color + 30);
    size_t clen = le16(color + 32);

    if (46 + nlen + xlen + clen > cd_len - at) {
      snprintf(err, errlen, "a broken zip directory");
      goto fail;
    }

    if (zip->n == MEMBERS_MAX) {
      snprintf(err, errlen, "too many members in the zip");
      goto fail;
    }

    if (zip->n == cap) {
      cap = cap ? cap * 2 : 16;
      DAW_ZIP_ENTRY *grown = realloc(zip->e, cap * sizeof *grown);

      if (!grown) {
        snprintf(err, errlen, "out of memory");
        goto fail;
      }

      zip->e = grown;
    }

    DAW_ZIP_ENTRY *entry = &zip->e[zip->n];
    memset(entry, 0, sizeof *entry);
    entry->method = le16(color + 10);
    entry->crc = le32(color + 16);
    entry->csize = le32(color + 20);
    entry->usize = le32(color + 24);
    entry->local = le32(color + 42);

    if (!zip64_extra(color + 46 + nlen, xlen, entry,
                     entry->usize == 0xffffffffu, entry->csize == 0xffffffffu,
                     entry->local == 0xffffffffu)) {
      snprintf(err, errlen, "a broken zip64 member");
      goto fail;
    }

    entry->name = malloc(nlen + 1);
    if (!entry->name) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }

    memcpy(entry->name, color + 46, nlen);
    entry->name[nlen] = '\0';
    zip->n++;
    at += 46 + nlen + xlen + clen;
  }

  return 1;
fail:
  for (size_t i = 0; i < zip->n; i++) {
    free(zip->e[i].name);
  }

  free(zip->e);
  zip->e = NULL;
  zip->n = 0;

  return 0;
}

/* `len` bytes at offset at, from the file or the bytes in memory */
static int read_at(const DAW_ZIP *zip, void *buf, size_t len, uint64_t at) {
  if (zip->mem) {
    if (at > zip->size || len > zip->size - at) {
      return 0;
    }

    memcpy(buf, zip->mem + at, len);
    return 1;
  }

  unsigned char *bytes = buf;
  while (len) {
    const long got = daw_os_pread(zip->fd, bytes, len, (int64_t)at);
    if (got < 0 && errno == EINTR) {
      continue;
    }

    if (got <= 0) {
      return 0;
    }

    bytes += got;
    len -= (size_t)got;
    at += (uint64_t)got;
  }

  return 1;
}

/* `zip`'s directory read from its end (zip->size bytes); 0 with err, `zip`
 * closed */
static int directory(DAW_ZIP *zip, char *err, size_t errlen) {
  /* the tail: the end record and its comment, and room for zip64's
   * record (56) and locator (20) before it */
  size_t tail_len =
      zip->size < TAIL_MAX + 76 ? (size_t)zip->size : TAIL_MAX + 76;
  uint64_t tail_at = zip->size - tail_len;
  uint64_t cd_at;
  uint64_t cd_len;
  unsigned char *tail = malloc(tail_len ? tail_len : 1);
  unsigned char *cd = NULL;
  int ok =
      tail && read_at(zip, tail, tail_len, tail_at) &&
      daw_zip_locate(tail, tail_len, tail_at, &cd_at, &cd_len, err, errlen);

  if (!tail) {
    snprintf(err, errlen, "out of memory");
  }

  if (ok &&
      (cd_len > CD_MAX || cd_at > zip->size || cd_len > zip->size - cd_at)) {
    snprintf(err, errlen, "a zip directory out of place");
    ok = 0;
  }

  if (ok) {
    cd = malloc(cd_len ? (size_t)cd_len : 1);
    ok = cd && read_at(zip, cd, (size_t)cd_len, cd_at) &&
         daw_zip_directory(zip, cd, (size_t)cd_len, err, errlen);

    if (!cd) {
      snprintf(err, errlen, "out of memory");
    }
  }

  free(tail);
  free(cd);

  if (!ok) {
    daw_zip_close(zip);
  }

  return ok;
}

int daw_zip_open(DAW_ZIP *zip, const char *path, char *err, size_t errlen) {
  memset(zip, 0, sizeof *zip);
  zip->fd = open(path, O_RDONLY | DAW_O_CLOEXEC);
  struct stat file_info;

  if (zip->fd < 0 || fstat(zip->fd, &file_info) != 0) {
    snprintf(err, errlen, "%s: %s", path, strerror(errno));
    if (zip->fd >= 0) {
      close(zip->fd);
    }

    zip->fd = -1;
    return 0;
  }

  zip->size = (uint64_t)file_info.st_size;
  return directory(zip, err, errlen);
}

int daw_zip_open_mem(DAW_ZIP *zip, const void *data, size_t len, char *err,
                     size_t errlen) {
  memset(zip, 0, sizeof *zip);
  zip->fd = -1;
  zip->mem = data;
  zip->size = len;

  return directory(zip, err, errlen);
}

void daw_zip_close(DAW_ZIP *zip) {
  for (size_t i = 0; i < zip->n; i++) {
    free(zip->e[i].name);
  }

  free(zip->e);
  if (zip->fd >= 0) {
    close(zip->fd);
  }

  memset(zip, 0, sizeof *zip);
  zip->fd = -1;
}

const DAW_ZIP_ENTRY *daw_zip_find(const DAW_ZIP *zip, const char *name) {
  for (size_t i = 0; i < zip->n; i++) {
    if (strcmp(zip->e[i].name, name) == 0) {
      return &zip->e[i];
    }
  }

  return NULL;
}

/* --- a member's bytes --------------------------------------------------- */

/* where `entry`'s data starts (past its local header); 0 with err */
static int data_at(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry, uint64_t *at,
                   char *err, size_t errlen) {
  unsigned char h[30];
  if (entry->local > zip->size || zip->size - entry->local < 30 ||
      !read_at(zip, h, 30, entry->local) || le32(h) != LOC_SIG) {
    snprintf(err, errlen, "%s: a broken local header", entry->name);
    return 0;
  }

  if (le16(h + 6) & 1) {
    snprintf(err, errlen, "%s: encrypted", entry->name);
    return 0;
  }

  *at = entry->local + 30 + le16(h + 26) + le16(h + 28);
  if (*at > zip->size || entry->csize > zip->size - *at) {
    snprintf(err, errlen, "%s: past the end of the zip", entry->name);
    return 0;
  }

  if (entry->method != 0 && entry->method != 8) {
    snprintf(err, errlen, "%s: compressed with method %u", entry->name,
             (unsigned)entry->method);
    return 0;
  }

  if (entry->method == 0 && entry->csize != entry->usize) {
    snprintf(err, errlen, "%s: a stored member of two sizes", entry->name);
    return 0;
  }

  return 1;
}

/* `entry`'s bytes whole into out (entry->usize long); 0 with err */
static int member(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry,
                  unsigned char *out, char *err, size_t errlen) {
  uint64_t at;
  if (!data_at(zip, entry, &at, err, errlen)) {
    return 0;
  }

  if (entry->method == 0) {
    if (!read_at(zip, out, (size_t)entry->usize, at)) {
      snprintf(err, errlen, "%s: a short read", entry->name);
      return 0;
    }
  }

  else {
    unsigned char *in = malloc(entry->csize ? (size_t)entry->csize : 1);
    const char *why = !in ? "out of memory"
                      : !read_at(zip, in, (size_t)entry->csize, at)
                          ? "a short read"
                      : ctui_inflate_raw(in, (size_t)entry->csize, out,
                                         (size_t)entry->usize) != 0
                          ? "a broken deflate stream"
                          : NULL;

    free(in);
    if (why) {
      snprintf(err, errlen, "%s: %s", entry->name, why);
      return 0;
    }
  }

  if (daw_crc32(0, out, (size_t)entry->usize) != entry->crc) {
    snprintf(err, errlen, "%s: its CRC doesn't match", entry->name);
    return 0;
  }

  return 1;
}

char *daw_zip_read(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry, uint64_t max,
                   size_t *len, char *err, size_t errlen) {
  if (entry->usize > max || entry->usize >= SIZE_MAX) {
    snprintf(err, errlen, "%s: too big (%llu bytes)", entry->name,
             (unsigned long long)entry->usize);
    return NULL;
  }

  char *out = malloc((size_t)entry->usize + 1);
  if (!out) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  if (!member(zip, entry, (unsigned char *)out, err, errlen)) {
    free(out);
    return NULL;
  }

  out[entry->usize] = '\0';
  *len = (size_t)entry->usize;
  return out;
}

int daw_zip_extract(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry,
                    const char *path, char *err, size_t errlen) {
  char tmp[4096];
  if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
    snprintf(err, errlen, "%s: the path is too long", path);
    return 0;
  }

  uint64_t at;
  if (!data_at(zip, entry, &at, err, errlen)) {
    return 0;
  }

  if (entry->method == 8 && entry->usize > INFLATE_MAX) {
    snprintf(err, errlen, "%s: too big to inflate (%llu bytes)", entry->name,
             (unsigned long long)entry->usize);
    return 0;
  }

  FILE *file = fopen(tmp, "wb");
  if (!file) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    return 0;
  }

  int ok = 1;
  if (entry->method == 0) {
    unsigned char *buf = malloc(COPY_CHUNK);
    uint32_t crc = 0;
    int got = buf != NULL;

    ok = got;
    for (uint64_t done = 0; ok && done < entry->usize;) {
      size_t part = entry->usize - done < COPY_CHUNK
                        ? (size_t)(entry->usize - done)
                        : COPY_CHUNK;
      ok = read_at(zip, buf, part, at + done) &&
           fwrite(buf, 1, part, file) == part;

      if (ok) {
        crc = daw_crc32(crc, buf, part);
      }

      done += part;
    }

    free(buf);
    if (!ok) {
      snprintf(err, errlen, "%s: %s", entry->name,
               got ? "a short read or write" : "out of memory");
    }

    else if (crc != entry->crc) {
      snprintf(err, errlen, "%s: its CRC doesn't match", entry->name);
      ok = 0;
    }
  }

  else {
    unsigned char *out = malloc(entry->usize ? (size_t)entry->usize : 1);
    if (!out) {
      snprintf(err, errlen, "out of memory");
      ok = 0;
    }

    else if (!member(zip, entry, out, err, errlen)) {
      ok = 0;
    }

    else if (fwrite(out, 1, (size_t)entry->usize, file) != entry->usize) {
      snprintf(err, errlen, "%s: a short write", tmp);
      ok = 0;
    }

    free(out);
  }

  if (fclose(file) != 0 && ok) {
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
