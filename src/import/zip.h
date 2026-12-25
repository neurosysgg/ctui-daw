#ifndef DAW_ZIP_H
#define DAW_ZIP_H

#include <stddef.h>
#include <stdint.h>

/* A zip file read (d3e: a .dawproject is one -- project.xml,
 * metadata.xml, audio/, plugins/): its members from the central
 * directory (zip64 too), each read into memory or extracted to a file,
 * stored or deflated (ctui's inflate), its CRC-32 checked; a file, or
 * bytes in memory (a Kilohearts plugin's state, v2). Nothing written
 * into it, no encryption, no spanning. */

typedef struct {
  char *name;      /* as stored ('/' between folders) */
  uint64_t local;  /* its local header's offset */
  uint64_t csize;  /* bytes in the file */
  uint64_t usize;  /* bytes once read */
  uint16_t method; /* 0 stored, 8 deflated */
  uint32_t crc;
} DAW_ZIP_ENTRY;

typedef struct {
  int fd;                   /* -1: in memory */
  const unsigned char *mem; /* the bytes, size long (NULL: a file) */
  uint64_t size;
  DAW_ZIP_ENTRY *e;
  size_t n;
} DAW_ZIP;

/* path's directory into `zip`; 0 with the reason in err */
int daw_zip_open(DAW_ZIP *zip, const char *path, char *err, size_t errlen);
/* the same over `len` bytes at data, which outlive `zip` (not copied) */
int daw_zip_open_mem(DAW_ZIP *zip, const void *data, size_t len, char *err,
                     size_t errlen);
void daw_zip_close(DAW_ZIP *zip);

/* the member called name, or NULL */
const DAW_ZIP_ENTRY *daw_zip_find(const DAW_ZIP *zip, const char *name);

/* the member's bytes (malloc'd, NUL-terminated, *len long) if at most max,
 * else NULL with the reason in err */
char *daw_zip_read(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry, uint64_t max,
                   size_t *len, char *err, size_t errlen);

/* the member written to path (path.tmp first, then renamed; a stored
 * one copied in pieces, a deflated one inflated whole); 0 with the
 * reason in err */
int daw_zip_extract(const DAW_ZIP *zip, const DAW_ZIP_ENTRY *entry,
                    const char *path, char *err, size_t errlen);

/* a central directory (cd_len bytes, as read from the file) into zip->e /
 * zip->n -- what daw_zip_open does with it, for the fuzzer to call
 * directly; 0 with err */
int daw_zip_directory(DAW_ZIP *zip, const unsigned char *cd, size_t cd_len,
                      char *err, size_t errlen);
/* where the central directory is and how long, from the end of the file
 * (tail, tail_len bytes, ending at the file's end, tail_at its offset); 0
 * with err */
int daw_zip_locate(const unsigned char *tail, size_t tail_len, uint64_t tail_at,
                   uint64_t *cd_at, uint64_t *cd_len, char *err, size_t errlen);

/* the CRC-32 (zip's, IEEE) of `len` bytes after crc (0 to start) */
uint32_t daw_crc32(uint32_t crc, const unsigned char *bytes, size_t len);

#endif
