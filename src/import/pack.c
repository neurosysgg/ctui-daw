#define _POSIX_C_SOURCE 200809L

#include "pack.h"

#include "core/deflate.h"
#include "files.h"
#include "zip.h"

#include "os/os.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* a gzip member's tar bytes at most (ctui's deflate takes no more) */
#define BLOCK (512 * 1024)
/* a member read back: its deflated bytes and its tar bytes at most */
#define MEMBER_MAX (4u * 1024 * 1024)
/* a plain one-member .tar.gz's tar at most */
#define WHOLE_MAX (1ull << 30)
/* a pax header's or a GNU long name's bytes at most */
#define META_MAX 65536
/* the marker a finished unpack leaves in its work folder */
#define MARKER ".unpacked"

int daw_pack_is(const char *path) {
  return daw_file_has_ext(path, ".tar.gz") || daw_file_has_ext(path, ".tgz");
}

int daw_pack_work_dir(const char *path, char *buf, size_t cap) {
  return daw_file_work_dir(path, "packages",
                           daw_file_has_ext(path, ".tgz") ? ".tgz" : ".tar.gz",
                           buf, cap);
}

static void put_le16(unsigned char *bytes, unsigned value) {
  bytes[0] = (unsigned char)(value & 0xff);
  bytes[1] = (unsigned char)((value >> 8) & 0xff);
}

static void put_le32(unsigned char *bytes, uint32_t value) {
  for (int i = 0; i < 4; i++) {
    bytes[i] = (unsigned char)((value >> (8 * i)) & 0xff);
  }
}

static uint32_t le32(const unsigned char *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* --- writing: the gzip's members ------------------------------------------ */

typedef struct {
  FILE *out;
  unsigned char *blk; /* BLOCK bytes of tar waiting */
  size_t n;
  uint64_t packed;
  int failed;
} GZ;

/* stored deflate blocks of at most 65535 bytes, the last one final */
static size_t stored(const unsigned char *src, size_t len, unsigned char *dst) {
  size_t at = 0;
  size_t off = 0;

  do {
    const size_t part = len - at > 65535 ? 65535 : len - at;
    dst[off] = at + part == len ? 1 : 0;
    put_le16(dst + off + 1, (unsigned)part);
    put_le16(dst + off + 3, (unsigned)(~part & 0xffff));
    memcpy(dst + off + 5, src + at, part);
    off += 5 + part;
    at += part;
  } while (at < len);

  return off;
}

static void gz_flush(GZ *gz) {
  if (!gz->n || gz->failed) {
    gz->n = 0;
    return;
  }

  /* ctui's deflate where it's smaller than storing it */
  size_t zlen = 0;
  unsigned char *packed = ctui_deflate_compress(gz->blk, gz->n, &zlen);
  const size_t store_len = gz->n + 5 * ((gz->n + 65534) / 65535);
  unsigned char *raw = NULL;
  size_t rlen;

  if (packed && zlen > 6 && zlen - 6 < store_len) {
    raw = packed + 2; /* the zlib framing off: a raw deflate stream */
    rlen = zlen - 6;
  }

  else {
    free(packed);
    packed = malloc(store_len);

    if (!packed) {
      gz->failed = 1;
      return;
    }

    raw = packed;
    rlen = stored(gz->blk, gz->n, packed);
  }

  /* ID1 ID2 CM FLG(FEXTRA) MTIME XFL OS(unix), XLEN 8: "CD", 4 bytes */
  const unsigned char head[16] = {0x1f, 0x8b, 8, 4, 0,   0,   0, 0,
                                  0,    3,    8, 0, 'C', 'D', 4, 0};
  unsigned char tail[8];
  unsigned char ext[4];

  put_le32(ext, (uint32_t)rlen);
  put_le32(tail, daw_crc32(0, gz->blk, gz->n));
  put_le32(tail + 4, (uint32_t)gz->n);

  if (fwrite(head, 1, 16, gz->out) != 16 || fwrite(ext, 1, 4, gz->out) != 4 ||
      fwrite(raw, 1, rlen, gz->out) != rlen ||
      fwrite(tail, 1, 8, gz->out) != 8) {
    gz->failed = 1;
  }

  gz->packed += 28 + rlen;
  free(packed);
  gz->n = 0;
}

static void gz_put(GZ *gz, const void *data, size_t len) {
  const unsigned char *bytes = data;
  while (len && !gz->failed) {
    const size_t part = BLOCK - gz->n < len ? BLOCK - gz->n : len;
    memcpy(gz->blk + gz->n, bytes, part);
    gz->n += part;
    bytes += part;
    len -= part;

    if (gz->n == BLOCK) {
      gz_flush(gz);
    }
  }
}

/* --- writing: the tar -------------------------------------------------- */

static void octal(char *field, size_t width, uint64_t value) {
  /* width - 1 digits, then a NUL */
  field[width - 1] = '\0';
  for (size_t i = width - 1; i-- > 0;) {
    field[i] = (char)('0' + (value & 7));
    value >>= 3;
  }
}

static void header(GZ *gz, const char *name, const char *prefix, char type,
                   uint64_t size, uint64_t mtime, unsigned mode) {
  char h[512];
  memset(h, 0, sizeof h);
  memcpy(h, name, strlen(name) < 100 ? strlen(name) : 100);
  octal(h + 100, 8, mode);
  octal(h + 108, 8, 0);
  octal(h + 116, 8, 0);
  octal(h + 124, 12, size);
  octal(h + 136, 12, mtime);
  memset(h + 148, ' ', 8);
  h[156] = type;
  memcpy(h + 257, "ustar", 6);
  memcpy(h + 263, "00", 2);

  if (prefix) {
    memcpy(h + 345, prefix, strlen(prefix) < 155 ? strlen(prefix) : 155);
  }

  unsigned sum = 0;
  for (size_t i = 0; i < sizeof h; i++) {
    sum += (unsigned char)h[i];
  }

  octal(h + 148, 7, sum);
  h[155] = ' ';
  gz_put(gz, h, sizeof h);
}

static void pad(GZ *gz, uint64_t size) {
  static const char zero[512];
  if (size % 512) {
    gz_put(gz, zero, 512 - (size_t)(size % 512));
  }
}

/* a pax record "LEN key=value\n", LEN counting itself */
static size_t pax_record(char *out, size_t cap, const char *key,
                         const char *value) {
  const size_t body = 1 + strlen(key) + 1 + strlen(value) + 1;
  size_t len = body + 1;

  while (len != body + (size_t)snprintf(NULL, 0, "%zu", len)) {
    len = body + (size_t)snprintf(NULL, 0, "%zu", len);
  }

  const int written = snprintf(out, cap, "%zu %s=%s\n", len, key, value);
  return written > 0 && (size_t)written < cap ? (size_t)written : 0;
}

/* an entry's header: ustar's name and prefix where the path fits, a pax
 * header before it where it doesn't (or the size is past ustar's) */
static void entry(GZ *gz, const char *path, char type, uint64_t size,
                  uint64_t mtime, unsigned mode) {
  const size_t text_len = strlen(path);
  char prefix[156] = "";
  const char *name = path;
  int fits = text_len <= 100;

  for (size_t i = text_len; !fits && i-- > 0;) {
    if (path[i] == '/' && i <= 155 && text_len - i - 1 <= 100 &&
        text_len - i - 1 > 0) {
      memcpy(prefix, path, i);
      prefix[i] = '\0';
      name = path + i + 1;
      fits = 1;
    }
  }

  const int big = size > 077777777777ull;
  if (!fits || big) {
    char rec[4400];
    char num[32];
    size_t len = 0;

    if (!fits) {
      len += pax_record(rec, sizeof rec, "path", path);
    }

    if (big) {
      snprintf(num, sizeof num, "%llu", (unsigned long long)size);
      len += pax_record(rec + len, sizeof rec - len, "size", num);
    }

    header(gz, "PaxHeader", NULL, 'x', len, mtime, 0644);
    gz_put(gz, rec, len);
    pad(gz, len);

    if (!fits) {
      prefix[0] = '\0';
      name = path; /* cut at 100: the pax path is the one read */
    }
  }

  header(gz, name, prefix[0] ? prefix : NULL, type, big ? 0 : size, mtime,
         mode);
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

/* dir/rel's entries into the tar under top/rel, names sorted (the same
 * folder packs to the same bytes) */
static int add_dir(GZ *gz, const char *dir, const char *rel, const char *top,
                   DAW_PACK_STATS *stats, char *err, size_t errlen) {
  char here[4096];
  snprintf(here, sizeof here, "%s%s%s", dir, rel[0] ? "/" : "", rel);
  DAW_OS_DIR *folder = daw_os_opendir(here);

  if (!folder) {
    snprintf(err, errlen, "%s: %s", here, strerror(errno));
    return 0;
  }

  char **names = NULL;
  size_t len = 0;
  const DAW_OS_DIRENT *the_entry;
  int ok = 1;

  while (ok && (the_entry = daw_os_readdir(folder)) != NULL) {
    /* dot files (the live hint's, an editor's) and half-written files
     * aren't the project's */
    if (the_entry->d_name[0] == '.' ||
        daw_file_has_ext(the_entry->d_name, ".tmp") ||
        daw_file_has_ext(the_entry->d_name, ".bak") ||
        !strcmp(the_entry->d_name, "ctui.log")) {
      continue;
    }

    char **m = realloc(names, (len + 1) * sizeof *names);
    ok = m && (m[len] = strdup(the_entry->d_name)) != NULL;

    if (m) {
      names = m;
      len += ok;
    }
  }

  daw_os_closedir(folder);
  if (!ok) {
    snprintf(err, errlen, "out of memory");
  }

  if (len) {
    qsort(names, len, sizeof *names, by_name);
  }

  for (size_t i = 0; ok && i < len; i++) {
    char sub[4096];
    char full[8200];
    char in_tar[4400];

    snprintf(sub, sizeof sub, "%s%s%s", rel, rel[0] ? "/" : "", names[i]);
    snprintf(full, sizeof full, "%s/%s", dir, sub);
    snprintf(in_tar, sizeof in_tar, "%s/%s", top, sub);
    struct stat file_info;
    struct stat other_file_info;

    if (stat(full, &file_info) != 0) {
      continue; /* gone meanwhile, or a broken link */
    }

    if (S_ISDIR(file_info.st_mode) && !daw_os_lstat(full, &other_file_info) &&
        daw_os_is_link(&other_file_info)) {
      /* a link to a file goes in as the file; to a folder it could take
       * anything, a library or the whole home, or never end */
      snprintf(err, errlen, "%s is a link to a folder: not packed", sub);
      ok = 0;
      break;
    }

    if (S_ISDIR(file_info.st_mode)) {
      char slashed[4402];
      snprintf(slashed, sizeof slashed, "%s/", in_tar);
      entry(gz, slashed, '5', 0, (uint64_t)file_info.st_mtime, 0755);
      ok = add_dir(gz, dir, sub, top, stats, err, errlen);
      continue;
    }

    if (!S_ISREG(file_info.st_mode)) {
      continue;
    }

    FILE *file = fopen(full, "rb");
    if (!file) {
      snprintf(err, errlen, "%s: %s", full, strerror(errno));
      ok = 0;
      break;
    }

    entry(gz, in_tar, '0', (uint64_t)file_info.st_size,
          (uint64_t)file_info.st_mtime, file_info.st_mode & 0111 ? 0755 : 0644);
    unsigned char buf[65536];
    uint64_t left = (uint64_t)file_info.st_size;

    while (left) {
      const size_t want = left < sizeof buf ? (size_t)left : sizeof buf;
      const size_t got = fread(buf, 1, want, file);

      gz_put(gz, buf, got);
      left -= got;

      if (got < want) {
        break; /* shorter than it was: said below */
      }
    }

    fclose(file);
    if (left) {
      snprintf(err, errlen, "%s: changed while packed", full);
      ok = 0;
      break;
    }

    pad(gz, (uint64_t)file_info.st_size);
    stats->files++;
    stats->bytes += (uint64_t)file_info.st_size;
  }

  for (size_t i = 0; i < len; i++) {
    free(names[i]);
  }

  free(names);
  return ok;
}

int daw_pack_write(const char *dir, const char *out, DAW_PACK_STATS *stats,
                   char *err, size_t errlen) {
  DAW_PACK_STATS mine = {0};
  stats = stats ? stats : &mine;
  *stats = (DAW_PACK_STATS){0};
  /* the top folder named after the folder */
  char top[1024];
  snprintf(top, sizeof top, "%s", dir);
  size_t len = strlen(top);

  while (len > 1 && top[len - 1] == '/') {
    top[--len] = '\0';
  }

  const char *slash = strrchr(top, '/');
  const char *name = slash ? slash + 1 : top;

  if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) {
    snprintf(err, errlen, "%s: name the folder itself", dir);
    return 0;
  }

  char tmp[4200];
  snprintf(tmp, sizeof tmp, "%s.tmp", out);
  GZ gz = {.out = fopen(tmp, "wb"), .blk = malloc(BLOCK)};

  if (!gz.out || !gz.blk) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    if (gz.out) {
      fclose(gz.out);
      remove(tmp);
    }

    free(gz.blk);
    return 0;
  }

  char topdir[1100];
  snprintf(topdir, sizeof topdir, "%s/", name);
  struct stat file_info;
  entry(&gz, topdir, '5', 0,
        stat(dir, &file_info) ? 0 : (uint64_t)file_info.st_mtime, 0755);

  int ok = add_dir(&gz, top, "", name, stats, err, errlen);
  static const char end[1024];

  gz_put(&gz, end, sizeof end); /* the end of the archive: two zero blocks */
  gz_flush(&gz);
  free(gz.blk);

  if (ok && gz.failed) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    ok = 0;
  }

  const int was = ok;
  ok = !fclose(gz.out) && ok;

  if (!ok || daw_os_rename(tmp, out)) {
    if (was) {
      snprintf(err, errlen, "%s: %s", out, strerror(errno));
    }

    remove(tmp);
    return 0;
  }

  stats->packed = gz.packed;
  return 1;
}

/* --- reading: the tar's entries ------------------------------------------ */

enum { T_HEAD, T_DATA, T_PAD, T_END };
enum { D_SKIP, D_FILE, D_PAX, D_LONG };

typedef struct {
  const char *dir;
  DAW_PACK_STATS *st;
  int state, data, zeros;
  unsigned char head[512];
  size_t head_n;
  uint64_t left, pad;
  FILE *f;
  char file[8200]; /* f's path, its time set once it's whole */
  int64_t mtime;
  char *meta; /* a pax header's or a long name's bytes */
  size_t meta_n;
  char next_path[4096]; /* the next entry's, from a pax header or 'L' */
  uint64_t next_size;
  int has_size;
  char *err;
  size_t errlen;
  int failed;
} TAR;

static uint64_t num_field(const unsigned char *bytes, size_t width) {
  if (bytes[0] & 0x80) {
    /* base-256 (GNU, star) */
    uint64_t value = 0;
    for (size_t i = 1; i < width; i++) {
      value = value << 8 | bytes[i];
    }

    return value;
  }

  uint64_t value = 0;
  size_t i = 0;

  while (i < width && bytes[i] == ' ') {
    i++;
  }

  for (; i < width && bytes[i] >= '0' && bytes[i] <= '7'; i++) {
    value = value << 3 | (uint64_t)(bytes[i] - '0');
  }

  return value;
}

static int fail(TAR *tar, const char *why, const char *what) {
  snprintf(tar->err, tar->errlen, "%s%s%s", why, what ? ": " : "",
           what ? what : "");
  tar->failed = 1;
  return 0;
}

/* an entry's path below the folder: the package's top folder dropped,
 * "./" too; NULL for the top folder itself, refused (err) when it would
 * leave the folder */
static const char *below(TAR *tar, char *path) {
  while (path[0] == '.' && path[1] == '/') {
    path += 2;
  }

  if (path[0] == '/') {
    fail(tar, "an absolute path in the package", path);
    return NULL;
  }

  char *slash = strchr(path, '/');
  char *rel = slash ? slash + 1 : path;
  size_t len = strlen(rel);

  while (len && rel[len - 1] == '/') {
    rel[--len] = '\0';
  }

  if (!len) {
    return NULL;
  }

  for (const char *c = rel; *c;) {
    const char *found = strchr(c, '/');
    const size_t text_len = found ? (size_t)(found - c) : strlen(c);

    if (text_len == 0 || (text_len == 2 && c[0] == '.' && c[1] == '.') ||
        (text_len == 1 && c[0] == '.')) {
      fail(tar, "a path leaving the folder in the package", rel);
      return NULL;
    }

    c += text_len + (found != NULL);
  }

  return rel;
}

static void pax_parse(TAR *tar) {
  size_t at = 0;
  while (at < tar->meta_n) {
    char *found = memchr(tar->meta + at, ' ', tar->meta_n - at);
    const size_t len = (size_t)strtoull(tar->meta + at, NULL, 10);

    if (!found || len == 0 || len > tar->meta_n - at ||
        found + 1 > tar->meta + at + len) {
      return;
    }

    char *kv = found + 1;
    char *eq = memchr(kv, '=', (size_t)(tar->meta + at + len - kv));
    const size_t vlen = eq ? (size_t)(tar->meta + at + len - 1 - (eq + 1)) : 0;

    if (eq && (size_t)(eq - kv) == 4 && !memcmp(kv, "path", 4) &&
        vlen < sizeof tar->next_path) {
      memcpy(tar->next_path, eq + 1, vlen);
      tar->next_path[vlen] = '\0';
    }

    else if (eq && (size_t)(eq - kv) == 4 && !memcmp(kv, "size", 4)) {
      tar->next_size = strtoull(eq + 1, NULL, 10);
      tar->has_size = 1;
    }

    at += len;
  }
}

/* the file written whole: closed, its time the package's (a project's
 * "saved" stays when it was, and its package isn't older than it) */
static void close_file(TAR *tar) {
  if (!tar->f) {
    return;
  }

  if (fclose(tar->f)) {
    fail(tar, strerror(errno), "a file of the package");
  }

  tar->f = NULL;
  daw_os_set_mtime(tar->file, (int64_t)tar->mtime);
}

static int tar_header(TAR *tar) {
  const unsigned char *h = tar->head;
  int zero = 1;

  for (size_t i = 0; i < 512 && zero; i++) {
    zero = !h[i];
  }

  if (zero) {
    if (++tar->zeros == 2) {
      tar->state = T_END;
    }

    return 1;
  }

  tar->zeros = 0;
  unsigned sum = 0;

  for (size_t i = 0; i < 512; i++) {
    sum += i >= 148 && i < 156 ? ' ' : h[i];
  }

  if (num_field(h + 148, 8) != sum) {
    return fail(tar, "a broken tar header in the package", NULL);
  }

  uint64_t size = num_field(h + 124, 12);
  char path[4096];

  if (tar->next_path[0]) {
    snprintf(path, sizeof path, "%s", tar->next_path);
  }

  else if (h[345] && !memcmp(h + 257, "ustar", 5)) {
    snprintf(path, sizeof path, "%.155s/%.100s", (const char *)h + 345,
             (const char *)h);
  }

  else {
    snprintf(path, sizeof path, "%.100s", (const char *)h);
  }

  const char type = (char)h[156];
  if (type != 'x' && type != 'g' && type != 'L') {
    if (tar->has_size) {
      size = tar->next_size;
    }

    tar->next_path[0] = '\0';
    tar->has_size = 0;
  }

  tar->left = size;
  tar->pad = size % 512 ? 512 - size % 512 : 0;
  tar->data = D_SKIP;
  tar->meta_n = 0;

  if (type == 'x' || type == 'L') {
    if (size >= META_MAX) {
      return fail(tar, "a header too long in the package", NULL);
    }

    tar->data = type == 'x' ? D_PAX : D_LONG;
  }

  else if (type == '0' || type == '\0' || type == '7' || type == '5') {
    const char *rel = below(tar, path);
    if (tar->failed) {
      return 0;
    }

    if (rel) {
      char full[8200];
      snprintf(full, sizeof full, "%s/%s", tar->dir, rel);

      if (type == '5') {
        if (!daw_file_mkdirs(full)) {
          return fail(tar, strerror(errno), full);
        }
      }

      else {
        char *slash = strrchr(full, '/');
        *slash = '\0';
        const int made = daw_file_mkdirs(full);

        *slash = '/';
        tar->f = made ? fopen(full, "wb") : NULL;

        if (!tar->f) {
          return fail(tar, strerror(errno), full);
        }

        snprintf(tar->file, sizeof tar->file, "%s", full);
        tar->mtime = (int64_t)num_field(h + 136, 12);
        tar->data = D_FILE;
        tar->st->files++;
        tar->st->bytes += size;
      }
    }
  }

  /* links, devices, global pax headers: their data skipped; the first two
   * counted, a package's reader says so */
  if (type == '1' || type == '2' || type == '3' || type == '4' || type == '6') {
    tar->st->skipped++;
  }

  tar->state = tar->left ? T_DATA : tar->pad ? T_PAD : T_HEAD;
  if (tar->state == T_HEAD) {
    close_file(tar);
  }

  return !tar->failed;
}

static void data_done(TAR *tar) {
  close_file(tar);
  if (tar->data == D_PAX) {
    pax_parse(tar);
  }

  else if (tar->data == D_LONG) {
    const size_t len = strnlen(tar->meta, tar->meta_n);
    if (len < sizeof tar->next_path) {
      memcpy(tar->next_path, tar->meta, len);
      tar->next_path[len] = '\0';
    }
  }

  tar->state = tar->pad ? T_PAD : T_HEAD;
}

/* `len` tar bytes on */
static int tar_feed(TAR *tar, const unsigned char *bytes, size_t len) {
  while (len && !tar->failed) {
    switch (tar->state) {
    case T_HEAD: {
      const size_t part = 512 - tar->head_n < len ? 512 - tar->head_n : len;
      memcpy(tar->head + tar->head_n, bytes, part);
      tar->head_n += part;
      bytes += part;
      len -= part;

      if (tar->head_n == 512) {
        tar->head_n = 0;
        tar_header(tar);
      }

      break;
    }

    case T_DATA: {
      const size_t left = tar->left < len ? (size_t)tar->left : len;
      if (tar->data == D_FILE && fwrite(bytes, 1, left, tar->f) != left) {
        return fail(tar, strerror(errno), "a file of the package");
      }

      if (tar->data == D_PAX || tar->data == D_LONG) {
        memcpy(tar->meta + tar->meta_n, bytes, left);
        tar->meta_n += left;
      }

      bytes += left;
      len -= left;
      tar->left -= left;

      if (!tar->left) {
        data_done(tar);
      }

      break;
    }

    case T_PAD: {
      const size_t pad = tar->pad < len ? (size_t)tar->pad : len;
      bytes += pad;
      len -= pad;
      tar->pad -= pad;

      if (!tar->pad) {
        tar->state = T_HEAD;
      }

      break;
    }

    default: /* past the end: whatever follows ignored */
      return 1;
    }
  }

  return !tar->failed;
}

/* --- reading: the gzip's members ----------------------------------------- */

typedef struct {
  FILE *f;
  const unsigned char *mem;
  size_t n, at;
} SRC;

static size_t src_read(SRC *source, void *buf, size_t len) {
  if (source->f) {
    return fread(buf, 1, len, source->f);
  }

  const size_t part =
      source->n - source->at < len ? source->n - source->at : len;
  memcpy(buf, source->mem + source->at, part);
  source->at += part;

  return part;
}

/* the rest of `source`, malloc'd (*count bytes), at most max */
static unsigned char *src_rest(SRC *source, size_t max, size_t *count) {
  size_t cap = 1 << 20;
  size_t len = 0;
  unsigned char *bytes = malloc(cap);
  size_t got;

  while (bytes && (got = src_read(source, bytes + len, cap - len)) > 0) {
    len += got;
    if (len == cap) {
      if (cap >= max) {
        free(bytes);
        return NULL;
      }

      unsigned char *mask = realloc(bytes, cap * 2);
      if (!mask) {
        free(bytes);
        return NULL;
      }

      bytes = mask;
      cap *= 2;
    }
  }

  *count = len;
  return bytes;
}

/* a NUL-terminated field of the gzip header skipped */
static int skip_z(SRC *source) {
  unsigned char letter;
  do {
    if (src_read(source, &letter, 1) != 1) {
      return 0;
    }
  } while (letter);

  return 1;
}

static int inflate_feed(TAR *tar, const unsigned char *in, size_t in_len,
                        uint32_t crc, uint32_t isize) {
  /* deflate makes at most 258 bytes of 2 bits (1032 to 1): a trailer
   * claiming more is broken, not a reason to allocate it */
  if ((uint64_t)isize > (uint64_t)in_len * 1032 + 1024) {
    return fail(tar, "a broken gzip member in the package", NULL);
  }

  unsigned char *out = malloc(isize ? isize : 1);
  if (!out) {
    return fail(tar, "out of memory", NULL);
  }

  int ok = ctui_inflate_raw(in, in_len, out, isize) == 0;
  if (!ok) {
    fail(tar, "a broken gzip member in the package", NULL);
  }

  else if (daw_crc32(0, out, isize) != crc) {
    ok = fail(tar, "a gzip member's CRC is wrong in the package", NULL);
  }

  else {
    ok = tar_feed(tar, out, isize);
  }

  free(out);
  return ok;
}

static int read_members(SRC *source, TAR *tar) {
  for (int first = 1;; first = 0) {
    unsigned char h[10];
    const size_t got = src_read(source, h, sizeof h);

    if (got == 0 && !first) {
      return 1;
    }

    if (got != sizeof h || h[0] != 0x1f || h[1] != 0x8b || h[2] != 8) {
      return fail(tar, first ? "not a gzip file" : "broken data after a member",
                  NULL);
    }

    const unsigned flg = h[3];
    int64_t clen = -1;

    if (flg & 4) {
      /* FEXTRA: our member's length */
      unsigned char xl[2];
      unsigned char x[65535];

      if (src_read(source, xl, 2) != 2) {
        return fail(tar, "a broken gzip header", NULL);
      }

      const size_t xlen = (size_t)xl[0] | (size_t)xl[1] << 8;
      if (src_read(source, x, xlen) != xlen) {
        return fail(tar, "a broken gzip header", NULL);
      }

      for (size_t at = 0; at + 4 <= xlen;) {
        const size_t len = (size_t)x[at + 2] | (size_t)x[at + 3] << 8;
        if (x[at] == 'C' && x[at + 1] == 'D' && len == 4 && at + 8 <= xlen) {
          clen = le32(x + at + 4);
        }

        at += 4 + len;
      }
    }

    if (((flg & 8) && !skip_z(source)) || ((flg & 16) && !skip_z(source))) {
      return fail(tar, "a broken gzip header", NULL);
    }

    if (flg & 2) {
      unsigned char hc[2];
      if (src_read(source, hc, 2) != 2) {
        return fail(tar, "a broken gzip header", NULL);
      }
    }

    if (clen >= 0) {
      if ((uint64_t)clen > MEMBER_MAX) {
        return fail(tar, "a gzip member too long", NULL);
      }

      unsigned char *in = malloc((size_t)clen + 8);
      if (!in) {
        return fail(tar, "out of memory", NULL);
      }

      if (src_read(source, in, (size_t)clen + 8) != (size_t)clen + 8) {
        free(in);
        return fail(tar, "the package ends early", NULL);
      }

      const uint32_t isize = le32(in + clen + 4);
      int ok = isize <= MEMBER_MAX &&
               inflate_feed(tar, in, (size_t)clen, le32(in + clen), isize);

      if (isize > MEMBER_MAX) {
        fail(tar, "a gzip member too long", NULL);
      }

      free(in);
      if (!ok) {
        return 0;
      }

      continue;
    }

    /* a plain .tar.gz: one member, whole */
    if (!first) {
      return fail(tar, "a gzip of several members without their lengths", NULL);
    }

    size_t len;
    unsigned char *in = src_rest(source, WHOLE_MAX, &len);

    if (!in || len < 8) {
      free(in);
      return fail(tar, in ? "the package ends early" : "the package is too big",
                  NULL);
    }

    const uint32_t isize = le32(in + len - 4);
    const int ok = inflate_feed(tar, in, len - 8, le32(in + len - 8), isize);

    free(in);
    return ok;
  }
}

static int unpack(SRC *source, const char *dir, DAW_PACK_STATS *stats,
                  char *err, size_t errlen) {
  DAW_PACK_STATS mine = {0};
  stats = stats ? stats : &mine;
  *stats = (DAW_PACK_STATS){0};
  DAW_OS_DIR *folder = daw_os_opendir(dir);

  if (folder) {
    const DAW_OS_DIRENT *entry;
    int empty = 1;

    while (empty && (entry = daw_os_readdir(folder)) != NULL) {
      empty = !strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..");
    }

    daw_os_closedir(folder);
    if (!empty) {
      snprintf(err, errlen, "%s: not empty", dir);
      return 0;
    }
  }

  else if (!daw_file_mkdirs(dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    return 0;
  }

  TAR *tar = calloc(1, sizeof *tar);
  char *meta = malloc(META_MAX);

  if (!tar || !meta) {
    free(tar);
    free(meta);
    snprintf(err, errlen, "out of memory");

    return 0;
  }

  tar->dir = dir;
  tar->st = stats;
  tar->meta = meta;
  tar->err = err;
  tar->errlen = errlen;
  int ok = read_members(source, tar);

  if (tar->f) {
    fclose(tar->f);
  }

  if (ok && tar->state != T_END && (tar->state != T_HEAD || tar->head_n)) {
    ok = fail(tar, "the package ends early", NULL);
  }

  free(meta);
  free(tar);
  return ok;
}

int daw_pack_read(const char *pkg, const char *dir, DAW_PACK_STATS *stats,
                  char *err, size_t errlen) {
  SRC source = {.f = fopen(pkg, "rb")};
  if (!source.f) {
    snprintf(err, errlen, "%s: %s", pkg, strerror(errno));
    return 0;
  }

  const int ok = unpack(&source, dir, stats, err, errlen);
  fclose(source.f);
  return ok;
}

int daw_pack_read_mem(const unsigned char *data, size_t len, const char *dir,
                      DAW_PACK_STATS *stats, char *err, size_t errlen) {
  SRC source = {.mem = data, .n = len};
  return unpack(&source, dir, stats, err, errlen);
}

/* --- a package as a song ------------------------------------------------- */

/* a work folder's contents removed (an unpack cut short) */
static void clear(const char *dir) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  if (!folder) {
    return;
  }

  const DAW_OS_DIRENT *entry;
  while ((entry = daw_os_readdir(folder)) != NULL) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
      continue;
    }

    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, entry->d_name);
    struct stat file_info;

    if (!daw_os_lstat(full, &file_info) && S_ISDIR(file_info.st_mode)) {
      clear(full);
      rmdir(full);
    }

    else {
      unlink(full);
    }
  }

  daw_os_closedir(folder);
}

int daw_pack_unpacked(const char *pkg, char *dir, size_t cap, char *err,
                      size_t errlen) {
  if (!daw_pack_work_dir(pkg, dir, cap)) {
    snprintf(err, errlen, "%s: no cache folder for it", pkg);
    return 0;
  }

  char marker[4200];
  snprintf(marker, sizeof marker, "%s/" MARKER, dir);
  struct stat file_info;

  if (stat(marker, &file_info) == 0) {
    return 1;
  }

  clear(dir);
  if (!daw_pack_read(pkg, dir, NULL, err, errlen)) {
    return 0;
  }

  return daw_file_put(marker, "", err, errlen);
}

int daw_pack_beside(const char *pkg, char *dir, size_t cap) {
  const size_t len = strlen(pkg);
  const size_t end = daw_file_has_ext(pkg, ".tgz") ? 4 : 7;

  if (!daw_pack_is(pkg) || len - end + 1 > cap) {
    return 0;
  }

  memcpy(dir, pkg, len - end);
  dir[len - end] = '\0';
  return 1;
}

int daw_pack_open_beside(const char *pkg, char *dir, size_t cap, char *err,
                         size_t errlen) {
  if (!daw_pack_beside(pkg, dir, cap)) {
    snprintf(err, errlen, "%s: not a package", pkg);
    return 0;
  }

  char json[4200];
  snprintf(json, sizeof json, "%s/project.json", dir);
  struct stat file_info;

  if (stat(json, &file_info) == 0) {
    return 1; /* unpacked before: the folder's the one worked on */
  }

  /* beside it first: one cut short never passes for a project */
  char part[4200];
  snprintf(part, sizeof part, "%s.part", dir);
  clear(part);
  rmdir(part);

  if (!daw_pack_read(pkg, part, NULL, err, errlen)) {
    clear(part);
    rmdir(part);
    return 0;
  }

  rmdir(dir); /* an empty one in the way */
  if (daw_os_rename(part, dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    clear(part);
    rmdir(part);

    return 0;
  }

  return 1;
}
