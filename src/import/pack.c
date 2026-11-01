#define _POSIX_C_SOURCE 200809L

#include "pack.h"

#include "core/deflate.h"
#include "files.h"
#include "zip.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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

static int has_ext(const char *path, const char *ext) {
  const size_t n = strlen(path), e = strlen(ext);
  return n > e && strcasecmp(path + n - e, ext) == 0;
}

int daw_pack_is(const char *path) {
  return has_ext(path, ".tar.gz") || has_ext(path, ".tgz");
}

int daw_pack_work_dir(const char *path, char *buf, size_t cap) {
  return daw_file_work_dir(
      path, "packages", has_ext(path, ".tgz") ? ".tgz" : ".tar.gz", buf, cap);
}

static void put_le16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)(v & 0xff);
  p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put_le32(unsigned char *p, uint32_t v) {
  for (int i = 0; i < 4; i++) {
    p[i] = (unsigned char)((v >> (8 * i)) & 0xff);
  }
}

static uint32_t le32(const unsigned char *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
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
static size_t stored(const unsigned char *src, size_t n, unsigned char *dst) {
  size_t at = 0, o = 0;
  do {
    const size_t k = n - at > 65535 ? 65535 : n - at;
    dst[o] = at + k == n ? 1 : 0;
    put_le16(dst + o + 1, (unsigned)k);
    put_le16(dst + o + 3, (unsigned)(~k & 0xffff));
    memcpy(dst + o + 5, src + at, k);
    o += 5 + k;
    at += k;
  } while (at < n);
  return o;
}

static void gz_flush(GZ *g) {
  if (!g->n || g->failed) {
    g->n = 0;
    return;
  }
  /* ctui's deflate where it's smaller than storing it */
  size_t zlen = 0;
  unsigned char *z = ctui_deflate_compress(g->blk, g->n, &zlen);
  const size_t store_len = g->n + 5 * ((g->n + 65534) / 65535);
  unsigned char *raw = NULL;
  size_t rlen;
  if (z && zlen > 6 && zlen - 6 < store_len) {
    raw = z + 2; /* the zlib framing off: a raw deflate stream */
    rlen = zlen - 6;
  } else {
    free(z);
    z = malloc(store_len);
    if (!z) {
      g->failed = 1;
      return;
    }
    raw = z;
    rlen = stored(g->blk, g->n, z);
  }
  /* ID1 ID2 CM FLG(FEXTRA) MTIME XFL OS(unix), XLEN 8: "CD", 4 bytes */
  const unsigned char head[16] = {0x1f, 0x8b, 8, 4, 0,   0,   0, 0,
                                  0,    3,    8, 0, 'C', 'D', 4, 0};
  unsigned char tail[8], ext[4];
  put_le32(ext, (uint32_t)rlen);
  put_le32(tail, daw_crc32(0, g->blk, g->n));
  put_le32(tail + 4, (uint32_t)g->n);
  if (fwrite(head, 1, 16, g->out) != 16 || fwrite(ext, 1, 4, g->out) != 4 ||
      fwrite(raw, 1, rlen, g->out) != rlen || fwrite(tail, 1, 8, g->out) != 8) {
    g->failed = 1;
  }
  g->packed += 28 + rlen;
  free(z);
  g->n = 0;
}

static void gz_put(GZ *g, const void *data, size_t len) {
  const unsigned char *p = data;
  while (len && !g->failed) {
    const size_t k = BLOCK - g->n < len ? BLOCK - g->n : len;
    memcpy(g->blk + g->n, p, k);
    g->n += k;
    p += k;
    len -= k;
    if (g->n == BLOCK) {
      gz_flush(g);
    }
  }
}

/* --- writing: the tar -------------------------------------------------- */

static void octal(char *field, size_t width, uint64_t v) {
  /* width - 1 digits, then a NUL */
  field[width - 1] = '\0';
  for (size_t i = width - 1; i-- > 0;) {
    field[i] = (char)('0' + (v & 7));
    v >>= 3;
  }
}

static void header(GZ *g, const char *name, const char *prefix, char type,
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
  gz_put(g, h, sizeof h);
}

static void pad(GZ *g, uint64_t size) {
  static const char zero[512];
  if (size % 512) {
    gz_put(g, zero, 512 - (size_t)(size % 512));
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
  const int n = snprintf(out, cap, "%zu %s=%s\n", len, key, value);
  return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

/* an entry's header: ustar's name and prefix where the path fits, a pax
 * header before it where it doesn't (or the size is past ustar's) */
static void entry(GZ *g, const char *path, char type, uint64_t size,
                  uint64_t mtime, unsigned mode) {
  const size_t n = strlen(path);
  char prefix[156] = "";
  const char *name = path;
  int fits = n <= 100;
  for (size_t i = n; !fits && i-- > 0;) {
    if (path[i] == '/' && i <= 155 && n - i - 1 <= 100 && n - i - 1 > 0) {
      memcpy(prefix, path, i);
      prefix[i] = '\0';
      name = path + i + 1;
      fits = 1;
    }
  }
  const int big = size > 077777777777ull;
  if (!fits || big) {
    char rec[4400], num[32];
    size_t len = 0;
    if (!fits) {
      len += pax_record(rec, sizeof rec, "path", path);
    }
    if (big) {
      snprintf(num, sizeof num, "%llu", (unsigned long long)size);
      len += pax_record(rec + len, sizeof rec - len, "size", num);
    }
    header(g, "PaxHeader", NULL, 'x', len, mtime, 0644);
    gz_put(g, rec, len);
    pad(g, len);
    if (!fits) {
      prefix[0] = '\0';
      name = path; /* cut at 100: the pax path is the one read */
    }
  }
  header(g, name, prefix[0] ? prefix : NULL, type, big ? 0 : size, mtime, mode);
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

/* dir/rel's entries into the tar under top/rel, names sorted (the same
 * folder packs to the same bytes) */
static int add_dir(GZ *g, const char *dir, const char *rel, const char *top,
                   DAW_PACK_STATS *st, char *err, size_t errlen) {
  char here[4096];
  snprintf(here, sizeof here, "%s%s%s", dir, rel[0] ? "/" : "", rel);
  DIR *d = opendir(here);
  if (!d) {
    snprintf(err, errlen, "%s: %s", here, strerror(errno));
    return 0;
  }
  char **names = NULL;
  size_t n = 0;
  struct dirent *de;
  int ok = 1;
  while (ok && (de = readdir(d)) != NULL) {
    /* dot files (the live hint's, an editor's) and half-written files
     * aren't the project's */
    if (de->d_name[0] == '.' || has_ext(de->d_name, ".tmp") ||
        has_ext(de->d_name, ".bak") || !strcmp(de->d_name, "ctui.log")) {
      continue;
    }
    char **m = realloc(names, (n + 1) * sizeof *names);
    ok = m && (m[n] = strdup(de->d_name)) != NULL;
    if (m) {
      names = m;
      n += ok;
    }
  }
  closedir(d);
  if (!ok) {
    snprintf(err, errlen, "out of memory");
  }
  if (n) {
    qsort(names, n, sizeof *names, by_name);
  }
  for (size_t i = 0; ok && i < n; i++) {
    char sub[4096], full[8200], in_tar[4400];
    snprintf(sub, sizeof sub, "%s%s%s", rel, rel[0] ? "/" : "", names[i]);
    snprintf(full, sizeof full, "%s/%s", dir, sub);
    snprintf(in_tar, sizeof in_tar, "%s/%s", top, sub);
    struct stat s, l;
    if (stat(full, &s) != 0) {
      continue; /* gone meanwhile, or a broken link */
    }
    if (S_ISDIR(s.st_mode) && !lstat(full, &l) && S_ISLNK(l.st_mode)) {
      /* a link to a file goes in as the file; to a folder it could take
       * anything, a library or the whole home, or never end */
      snprintf(err, errlen, "%s is a link to a folder: not packed", sub);
      ok = 0;
      break;
    }
    if (S_ISDIR(s.st_mode)) {
      char slashed[4402];
      snprintf(slashed, sizeof slashed, "%s/", in_tar);
      entry(g, slashed, '5', 0, (uint64_t)s.st_mtim.tv_sec, 0755);
      ok = add_dir(g, dir, sub, top, st, err, errlen);
      continue;
    }
    if (!S_ISREG(s.st_mode)) {
      continue;
    }
    FILE *f = fopen(full, "rb");
    if (!f) {
      snprintf(err, errlen, "%s: %s", full, strerror(errno));
      ok = 0;
      break;
    }
    entry(g, in_tar, '0', (uint64_t)s.st_size, (uint64_t)s.st_mtim.tv_sec,
          s.st_mode & 0111 ? 0755 : 0644);
    unsigned char buf[65536];
    uint64_t left = (uint64_t)s.st_size;
    while (left) {
      const size_t want = left < sizeof buf ? (size_t)left : sizeof buf;
      const size_t got = fread(buf, 1, want, f);
      gz_put(g, buf, got);
      left -= got;
      if (got < want) {
        break; /* shorter than it was: said below */
      }
    }
    fclose(f);
    if (left) {
      snprintf(err, errlen, "%s: changed while packed", full);
      ok = 0;
      break;
    }
    pad(g, (uint64_t)s.st_size);
    st->files++;
    st->bytes += (uint64_t)s.st_size;
  }
  for (size_t i = 0; i < n; i++) {
    free(names[i]);
  }
  free(names);
  return ok;
}

int daw_pack_write(const char *dir, const char *out, DAW_PACK_STATS *st,
                   char *err, size_t errlen) {
  DAW_PACK_STATS mine = {0};
  st = st ? st : &mine;
  *st = (DAW_PACK_STATS){0};
  /* the top folder named after the folder */
  char top[1024];
  snprintf(top, sizeof top, "%s", dir);
  size_t tl = strlen(top);
  while (tl > 1 && top[tl - 1] == '/') {
    top[--tl] = '\0';
  }
  const char *slash = strrchr(top, '/');
  const char *name = slash ? slash + 1 : top;
  if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) {
    snprintf(err, errlen, "%s: name the folder itself", dir);
    return 0;
  }
  char tmp[4200];
  snprintf(tmp, sizeof tmp, "%s.tmp", out);
  GZ g = {.out = fopen(tmp, "wb"), .blk = malloc(BLOCK)};
  if (!g.out || !g.blk) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    if (g.out) {
      fclose(g.out);
      remove(tmp);
    }
    free(g.blk);
    return 0;
  }
  char topdir[1100];
  snprintf(topdir, sizeof topdir, "%s/", name);
  struct stat s;
  entry(&g, topdir, '5', 0, stat(dir, &s) ? 0 : (uint64_t)s.st_mtim.tv_sec,
        0755);
  int ok = add_dir(&g, top, "", name, st, err, errlen);
  static const char end[1024];
  gz_put(&g, end, sizeof end); /* the end of the archive: two zero blocks */
  gz_flush(&g);
  free(g.blk);
  if (ok && g.failed) {
    snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
    ok = 0;
  }
  const int was = ok;
  ok = !fclose(g.out) && ok;
  if (!ok || rename(tmp, out)) {
    if (was) {
      snprintf(err, errlen, "%s: %s", out, strerror(errno));
    }
    remove(tmp);
    return 0;
  }
  st->packed = g.packed;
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

static uint64_t num_field(const unsigned char *p, size_t width) {
  if (p[0] & 0x80) { /* base-256 (GNU, star) */
    uint64_t v = 0;
    for (size_t i = 1; i < width; i++) {
      v = v << 8 | p[i];
    }
    return v;
  }
  uint64_t v = 0;
  size_t i = 0;
  while (i < width && p[i] == ' ') {
    i++;
  }
  for (; i < width && p[i] >= '0' && p[i] <= '7'; i++) {
    v = v << 3 | (uint64_t)(p[i] - '0');
  }
  return v;
}

static int fail(TAR *t, const char *why, const char *what) {
  snprintf(t->err, t->errlen, "%s%s%s", why, what ? ": " : "",
           what ? what : "");
  t->failed = 1;
  return 0;
}

/* an entry's path below the folder: the package's top folder dropped,
 * "./" too; NULL for the top folder itself, refused (err) when it would
 * leave the folder */
static const char *below(TAR *t, char *path) {
  while (path[0] == '.' && path[1] == '/') {
    path += 2;
  }
  if (path[0] == '/') {
    fail(t, "an absolute path in the package", path);
    return NULL;
  }
  char *slash = strchr(path, '/');
  char *rel = slash ? slash + 1 : path;
  size_t n = strlen(rel);
  while (n && rel[n - 1] == '/') {
    rel[--n] = '\0';
  }
  if (!n) {
    return NULL;
  }
  for (const char *c = rel; *c;) {
    const char *e = strchr(c, '/');
    const size_t k = e ? (size_t)(e - c) : strlen(c);
    if (k == 0 || (k == 2 && c[0] == '.' && c[1] == '.') ||
        (k == 1 && c[0] == '.')) {
      fail(t, "a path leaving the folder in the package", rel);
      return NULL;
    }
    c += k + (e != NULL);
  }
  return rel;
}

static void pax_parse(TAR *t) {
  size_t at = 0;
  while (at < t->meta_n) {
    char *sp = memchr(t->meta + at, ' ', t->meta_n - at);
    const size_t len = (size_t)strtoull(t->meta + at, NULL, 10);
    if (!sp || len == 0 || len > t->meta_n - at ||
        sp + 1 > t->meta + at + len) {
      return;
    }
    char *kv = sp + 1, *eq = memchr(kv, '=', (size_t)(t->meta + at + len - kv));
    const size_t vlen = eq ? (size_t)(t->meta + at + len - 1 - (eq + 1)) : 0;
    if (eq && (size_t)(eq - kv) == 4 && !memcmp(kv, "path", 4) &&
        vlen < sizeof t->next_path) {
      memcpy(t->next_path, eq + 1, vlen);
      t->next_path[vlen] = '\0';
    } else if (eq && (size_t)(eq - kv) == 4 && !memcmp(kv, "size", 4)) {
      t->next_size = strtoull(eq + 1, NULL, 10);
      t->has_size = 1;
    }
    at += len;
  }
}

/* the file written whole: closed, its time the package's (a project's
 * "saved" stays when it was, and its package isn't older than it) */
static void close_file(TAR *t) {
  if (!t->f) {
    return;
  }
  if (fclose(t->f)) {
    fail(t, strerror(errno), "a file of the package");
  }
  t->f = NULL;
  const struct timespec ts[2] = {{(time_t)t->mtime, 0}, {(time_t)t->mtime, 0}};
  utimensat(AT_FDCWD, t->file, ts, 0);
}

static int tar_header(TAR *t) {
  const unsigned char *h = t->head;
  int zero = 1;
  for (size_t i = 0; i < 512 && zero; i++) {
    zero = !h[i];
  }
  if (zero) {
    if (++t->zeros == 2) {
      t->state = T_END;
    }
    return 1;
  }
  t->zeros = 0;
  unsigned sum = 0;
  for (size_t i = 0; i < 512; i++) {
    sum += i >= 148 && i < 156 ? ' ' : h[i];
  }
  if (num_field(h + 148, 8) != sum) {
    return fail(t, "a broken tar header in the package", NULL);
  }
  uint64_t size = num_field(h + 124, 12);
  char path[4096];
  if (t->next_path[0]) {
    snprintf(path, sizeof path, "%s", t->next_path);
  } else if (h[345] && !memcmp(h + 257, "ustar", 5)) {
    snprintf(path, sizeof path, "%.155s/%.100s", (const char *)h + 345,
             (const char *)h);
  } else {
    snprintf(path, sizeof path, "%.100s", (const char *)h);
  }
  const char type = (char)h[156];
  if (type != 'x' && type != 'g' && type != 'L') {
    if (t->has_size) {
      size = t->next_size;
    }
    t->next_path[0] = '\0';
    t->has_size = 0;
  }
  t->left = size;
  t->pad = size % 512 ? 512 - size % 512 : 0;
  t->data = D_SKIP;
  t->meta_n = 0;
  if (type == 'x' || type == 'L') {
    if (size >= META_MAX) {
      return fail(t, "a header too long in the package", NULL);
    }
    t->data = type == 'x' ? D_PAX : D_LONG;
  } else if (type == '0' || type == '\0' || type == '7' || type == '5') {
    const char *rel = below(t, path);
    if (t->failed) {
      return 0;
    }
    if (rel) {
      char full[8200];
      snprintf(full, sizeof full, "%s/%s", t->dir, rel);
      if (type == '5') {
        if (!daw_file_mkdirs(full)) {
          return fail(t, strerror(errno), full);
        }
      } else {
        char *slash = strrchr(full, '/');
        *slash = '\0';
        const int made = daw_file_mkdirs(full);
        *slash = '/';
        t->f = made ? fopen(full, "wb") : NULL;
        if (!t->f) {
          return fail(t, strerror(errno), full);
        }
        snprintf(t->file, sizeof t->file, "%s", full);
        t->mtime = (int64_t)num_field(h + 136, 12);
        t->data = D_FILE;
        t->st->files++;
        t->st->bytes += size;
      }
    }
  }
  /* links, devices, global pax headers: their data skipped; the first two
   * counted, a package's reader says so */
  if (type == '1' || type == '2' || type == '3' || type == '4' || type == '6') {
    t->st->skipped++;
  }
  t->state = t->left ? T_DATA : t->pad ? T_PAD : T_HEAD;
  if (t->state == T_HEAD) {
    close_file(t);
  }
  return !t->failed;
}

static void data_done(TAR *t) {
  close_file(t);
  if (t->data == D_PAX) {
    pax_parse(t);
  } else if (t->data == D_LONG) {
    const size_t n = strnlen(t->meta, t->meta_n);
    if (n < sizeof t->next_path) {
      memcpy(t->next_path, t->meta, n);
      t->next_path[n] = '\0';
    }
  }
  t->state = t->pad ? T_PAD : T_HEAD;
}

/* n tar bytes on */
static int tar_feed(TAR *t, const unsigned char *p, size_t n) {
  while (n && !t->failed) {
    switch (t->state) {
    case T_HEAD: {
      const size_t k = 512 - t->head_n < n ? 512 - t->head_n : n;
      memcpy(t->head + t->head_n, p, k);
      t->head_n += k;
      p += k;
      n -= k;
      if (t->head_n == 512) {
        t->head_n = 0;
        tar_header(t);
      }
      break;
    }
    case T_DATA: {
      const size_t k = t->left < n ? (size_t)t->left : n;
      if (t->data == D_FILE && fwrite(p, 1, k, t->f) != k) {
        return fail(t, strerror(errno), "a file of the package");
      }
      if (t->data == D_PAX || t->data == D_LONG) {
        memcpy(t->meta + t->meta_n, p, k);
        t->meta_n += k;
      }
      p += k;
      n -= k;
      t->left -= k;
      if (!t->left) {
        data_done(t);
      }
      break;
    }
    case T_PAD: {
      const size_t k = t->pad < n ? (size_t)t->pad : n;
      p += k;
      n -= k;
      t->pad -= k;
      if (!t->pad) {
        t->state = T_HEAD;
      }
      break;
    }
    default: /* past the end: whatever follows ignored */
      return 1;
    }
  }
  return !t->failed;
}

/* --- reading: the gzip's members ----------------------------------------- */

typedef struct {
  FILE *f;
  const unsigned char *mem;
  size_t n, at;
} SRC;

static size_t src_read(SRC *s, void *buf, size_t n) {
  if (s->f) {
    return fread(buf, 1, n, s->f);
  }
  const size_t k = s->n - s->at < n ? s->n - s->at : n;
  memcpy(buf, s->mem + s->at, k);
  s->at += k;
  return k;
}

/* the rest of s, malloc'd (*n bytes), at most max */
static unsigned char *src_rest(SRC *s, size_t max, size_t *n) {
  size_t cap = 1 << 20, len = 0;
  unsigned char *b = malloc(cap);
  size_t got;
  while (b && (got = src_read(s, b + len, cap - len)) > 0) {
    len += got;
    if (len == cap) {
      if (cap >= max) {
        free(b);
        return NULL;
      }
      unsigned char *m = realloc(b, cap * 2);
      if (!m) {
        free(b);
        return NULL;
      }
      b = m;
      cap *= 2;
    }
  }
  *n = len;
  return b;
}

/* a NUL-terminated field of the gzip header skipped */
static int skip_z(SRC *s) {
  unsigned char c;
  do {
    if (src_read(s, &c, 1) != 1) {
      return 0;
    }
  } while (c);
  return 1;
}

static int inflate_feed(TAR *t, const unsigned char *in, size_t in_len,
                        uint32_t crc, uint32_t isize) {
  /* deflate makes at most 258 bytes of 2 bits (1032 to 1): a trailer
   * claiming more is broken, not a reason to allocate it */
  if ((uint64_t)isize > (uint64_t)in_len * 1032 + 1024) {
    return fail(t, "a broken gzip member in the package", NULL);
  }
  unsigned char *out = malloc(isize ? isize : 1);
  if (!out) {
    return fail(t, "out of memory", NULL);
  }
  int ok = ctui_inflate_raw(in, in_len, out, isize) == 0;
  if (!ok) {
    fail(t, "a broken gzip member in the package", NULL);
  } else if (daw_crc32(0, out, isize) != crc) {
    ok = fail(t, "a gzip member's CRC is wrong in the package", NULL);
  } else {
    ok = tar_feed(t, out, isize);
  }
  free(out);
  return ok;
}

static int read_members(SRC *s, TAR *t) {
  for (int first = 1;; first = 0) {
    unsigned char h[10];
    const size_t got = src_read(s, h, sizeof h);
    if (got == 0 && !first) {
      return 1;
    }
    if (got != sizeof h || h[0] != 0x1f || h[1] != 0x8b || h[2] != 8) {
      return fail(t, first ? "not a gzip file" : "broken data after a member",
                  NULL);
    }
    const unsigned flg = h[3];
    int64_t clen = -1;
    if (flg & 4) { /* FEXTRA: our member's length */
      unsigned char xl[2], x[65535];
      if (src_read(s, xl, 2) != 2) {
        return fail(t, "a broken gzip header", NULL);
      }
      const size_t xlen = (size_t)xl[0] | (size_t)xl[1] << 8;
      if (src_read(s, x, xlen) != xlen) {
        return fail(t, "a broken gzip header", NULL);
      }
      for (size_t at = 0; at + 4 <= xlen;) {
        const size_t len = (size_t)x[at + 2] | (size_t)x[at + 3] << 8;
        if (x[at] == 'C' && x[at + 1] == 'D' && len == 4 && at + 8 <= xlen) {
          clen = le32(x + at + 4);
        }
        at += 4 + len;
      }
    }
    if (((flg & 8) && !skip_z(s)) || ((flg & 16) && !skip_z(s))) {
      return fail(t, "a broken gzip header", NULL);
    }
    if (flg & 2) {
      unsigned char hc[2];
      if (src_read(s, hc, 2) != 2) {
        return fail(t, "a broken gzip header", NULL);
      }
    }
    if (clen >= 0) {
      if ((uint64_t)clen > MEMBER_MAX) {
        return fail(t, "a gzip member too long", NULL);
      }
      unsigned char *in = malloc((size_t)clen + 8);
      if (!in) {
        return fail(t, "out of memory", NULL);
      }
      if (src_read(s, in, (size_t)clen + 8) != (size_t)clen + 8) {
        free(in);
        return fail(t, "the package ends early", NULL);
      }
      const uint32_t isize = le32(in + clen + 4);
      int ok = isize <= MEMBER_MAX &&
               inflate_feed(t, in, (size_t)clen, le32(in + clen), isize);
      if (isize > MEMBER_MAX) {
        fail(t, "a gzip member too long", NULL);
      }
      free(in);
      if (!ok) {
        return 0;
      }
      continue;
    }
    /* a plain .tar.gz: one member, whole */
    if (!first) {
      return fail(t, "a gzip of several members without their lengths", NULL);
    }
    size_t n;
    unsigned char *in = src_rest(s, WHOLE_MAX, &n);
    if (!in || n < 8) {
      free(in);
      return fail(t, in ? "the package ends early" : "the package is too big",
                  NULL);
    }
    const uint32_t isize = le32(in + n - 4);
    const int ok = inflate_feed(t, in, n - 8, le32(in + n - 8), isize);
    free(in);
    return ok;
  }
}

static int unpack(SRC *s, const char *dir, DAW_PACK_STATS *st, char *err,
                  size_t errlen) {
  DAW_PACK_STATS mine = {0};
  st = st ? st : &mine;
  *st = (DAW_PACK_STATS){0};
  DIR *d = opendir(dir);
  if (d) {
    struct dirent *de;
    int empty = 1;
    while (empty && (de = readdir(d)) != NULL) {
      empty = !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..");
    }
    closedir(d);
    if (!empty) {
      snprintf(err, errlen, "%s: not empty", dir);
      return 0;
    }
  } else if (!daw_file_mkdirs(dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    return 0;
  }
  TAR *t = calloc(1, sizeof *t);
  char *meta = malloc(META_MAX);
  if (!t || !meta) {
    free(t);
    free(meta);
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  t->dir = dir;
  t->st = st;
  t->meta = meta;
  t->err = err;
  t->errlen = errlen;
  int ok = read_members(s, t);
  if (t->f) {
    fclose(t->f);
  }
  if (ok && t->state != T_END && (t->state != T_HEAD || t->head_n)) {
    ok = fail(t, "the package ends early", NULL);
  }
  free(meta);
  free(t);
  return ok;
}

int daw_pack_read(const char *pkg, const char *dir, DAW_PACK_STATS *st,
                  char *err, size_t errlen) {
  SRC s = {.f = fopen(pkg, "rb")};
  if (!s.f) {
    snprintf(err, errlen, "%s: %s", pkg, strerror(errno));
    return 0;
  }
  const int ok = unpack(&s, dir, st, err, errlen);
  fclose(s.f);
  return ok;
}

int daw_pack_read_mem(const unsigned char *data, size_t n, const char *dir,
                      DAW_PACK_STATS *st, char *err, size_t errlen) {
  SRC s = {.mem = data, .n = n};
  return unpack(&s, dir, st, err, errlen);
}

/* --- a package as a song ------------------------------------------------- */

/* a work folder's contents removed (an unpack cut short) */
static void clear(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) {
    return;
  }
  struct dirent *de;
  while ((de = readdir(d)) != NULL) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
      continue;
    }
    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s;
    if (!lstat(full, &s) && S_ISDIR(s.st_mode)) {
      clear(full);
      rmdir(full);
    } else {
      unlink(full);
    }
  }
  closedir(d);
}

int daw_pack_unpacked(const char *pkg, char *dir, size_t cap, char *err,
                      size_t errlen) {
  if (!daw_pack_work_dir(pkg, dir, cap)) {
    snprintf(err, errlen, "%s: no cache folder for it", pkg);
    return 0;
  }
  char marker[4200];
  snprintf(marker, sizeof marker, "%s/" MARKER, dir);
  struct stat s;
  if (stat(marker, &s) == 0) {
    return 1;
  }
  clear(dir);
  if (!daw_pack_read(pkg, dir, NULL, err, errlen)) {
    return 0;
  }
  return daw_file_put(marker, "", err, errlen);
}

int daw_pack_beside(const char *pkg, char *dir, size_t cap) {
  const size_t n = strlen(pkg), e = has_ext(pkg, ".tgz") ? 4 : 7;
  if (!daw_pack_is(pkg) || n - e + 1 > cap) {
    return 0;
  }
  memcpy(dir, pkg, n - e);
  dir[n - e] = '\0';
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
  struct stat s;
  if (stat(json, &s) == 0) {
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
  if (rename(part, dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    clear(part);
    rmdir(part);
    return 0;
  }
  return 1;
}
