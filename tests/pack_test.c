/* A project packed (import/pack.h): a folder into a .tar.gz and back to
 * the same files -- subfolders, an empty file, a path past ustar's 100
 * and 255 bytes, a file across several gzip members; a plain one-member
 * .tar.gz read too; what would leave the folder refused, a broken
 * member found, a folder not empty not written into. */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "import/files.h"
#include "import/pack.h"
#include "import/zip.h"
#include "os/os.h"

static char root[256];

static void put(const char *rel, const void *data, size_t n) {
  char path[4400], err[256];
  snprintf(path, sizeof path, "%s/%s", root, rel);
  char *slash = strrchr(path, '/');
  *slash = '\0';
  daw_file_mkdirs(path);
  *slash = '/';
  daw_file_write(path, data, n, err, sizeof err);
}

/* two files' bytes the same */
static int same(const char *a, const char *b) {
  char pa[4400], pb[4400];
  snprintf(pa, sizeof pa, "%s/%s", root, a);
  snprintf(pb, sizeof pb, "%s/%s", root, b);
  return daw_file_same(pa, pb);
}

static void rm_tree(const char *dir) {
  DAW_OS_DIR *d = daw_os_opendir(dir);
  if (!d) {
    return;
  }
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
      continue;
    }
    char full[4400];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s;
    if (!daw_os_lstat(full, &s) && S_ISDIR(s.st_mode)) {
      rm_tree(full);
    } else {
      unlink(full);
    }
  }
  daw_os_closedir(d);
  rmdir(dir);
}

static char long_dir[300], long_file[300], longer[600];

static void round_trip(void) {
  /* the folder: a project's shape, a long path, a file of 1.3 MB */
  put("song/project.json", "{\"ctui-daw\": \"project\"}", 23);
  put("song/import.txt", "", 0);
  unsigned char *big = malloc(1300000);
  for (size_t i = 0; i < 1300000; i++) {
    big[i] =
        (unsigned char)(i % 7 == 0 ? rand()
                                   : (int)(i / 1000)); /* some of it shrinks */
  }
  put("song/samples/big.wav", big, 1300000);
  free(big);
  memset(long_dir, 'd', 120);
  long_dir[120] = '\0';
  memset(long_file, 'f', 90);
  long_file[90] = '\0';
  snprintf(longer, sizeof longer, "song/%s/%s/%s.wav", long_dir, long_dir,
           long_file); /* 340 bytes: past the prefix too, a pax path */
  char rel[700];
  snprintf(rel, sizeof rel, "song/%s/%s.wav", long_dir, long_file);
  put(rel, "a long one", 10);
  put(longer, "a longer one", 12);
  put("song/.hidden", "x", 1);
  put("song/samples/half.wav.tmp", "x", 1);

  char dir[300], pkg[300], back[300], err[512];
  snprintf(dir, sizeof dir, "%s/song", root);
  snprintf(pkg, sizeof pkg, "%s/song.tar.gz", root);
  snprintf(back, sizeof back, "%s/back", root);
  DAW_PACK_STATS st;
  int ok = daw_pack_write(dir, pkg, &st, err, sizeof err);
  DAW_TEST_ASSERT(ok, "packed (%s)", ok ? "" : err);
  DAW_TEST_ASSERT(st.files == 5, "five files in it (%zu): no dot file, no .tmp",
                  st.files);
  DAW_TEST_ASSERT(st.packed < st.bytes, "smaller packed (%llu of %llu)",
                  (unsigned long long)st.packed, (unsigned long long)st.bytes);
  DAW_TEST_ASSERT(daw_pack_is(pkg) && !daw_pack_is(dir), "named as a package");
  char beside[300];
  DAW_TEST_ASSERT(daw_pack_beside(pkg, beside, sizeof beside) &&
                      !strcmp(beside, dir),
                  "the folder beside it is the one packed");

  DAW_PACK_STATS rs;
  ok = daw_pack_read(pkg, back, &rs, err, sizeof err);
  DAW_TEST_ASSERT(ok, "unpacked (%s)", ok ? "" : err);
  DAW_TEST_ASSERT(rs.files == 5 && rs.bytes == st.bytes,
                  "the same files and bytes out (%zu)", rs.files);
  DAW_TEST_ASSERT(same("song/project.json", "back/project.json") &&
                      same("song/import.txt", "back/import.txt") &&
                      same("song/samples/big.wav", "back/samples/big.wav"),
                  "the files the same, its top folder dropped");
  char a[700], b[700];
  snprintf(a, sizeof a, "song/%s/%s.wav", long_dir, long_file);
  snprintf(b, sizeof b, "back/%s/%s.wav", long_dir, long_file);
  DAW_TEST_ASSERT(same(a, b), "a path past 100 bytes (ustar's prefix)");
  snprintf(b, sizeof b, "back/%s", longer + 5);
  DAW_TEST_ASSERT(same(longer, b), "a path past 255 bytes (pax)");
  snprintf(b, sizeof b, "%s/back/.hidden", root);
  struct stat s;
  DAW_TEST_ASSERT(stat(b, &s) != 0, "the dot file left out");

  ok = daw_pack_read(pkg, back, NULL, err, sizeof err);
  DAW_TEST_ASSERT(!ok && strstr(err, "not empty"),
                  "not into a folder with files (%s)", err);

  /* the same folder packs to the same bytes */
  char again[300];
  snprintf(again, sizeof again, "%s/again.tar.gz", root);
  daw_pack_write(dir, again, NULL, err, sizeof err);
  DAW_TEST_ASSERT(daw_file_same(pkg, again), "packed twice: the same bytes");

  /* a member broken in the middle */
  size_t n;
  unsigned char *bytes =
      (unsigned char *)daw_file_bytes(pkg, 1 << 26, &n, "", err, sizeof err);
  bytes[n / 2] ^= 0x55;
  char broken[300];
  snprintf(broken, sizeof broken, "%s/broken", root);
  ok = daw_pack_read_mem(bytes, n, broken, NULL, err, sizeof err);
  DAW_TEST_ASSERT(!ok, "a broken member refused (%s)", err);
  /* cut short */
  rm_tree(broken);
  ok = daw_pack_read_mem(bytes, n / 3, broken, NULL, err, sizeof err);
  DAW_TEST_ASSERT(!ok, "a package cut short refused (%s)", err);
  free(bytes);
}

static char plain_type = '0';

/* a tar of one entry named name (its data text), as a plain one-member
 * gzip: stored deflate blocks, no lengths of ours */
static unsigned char *plain(const char *name, const char *text, size_t *len) {
  const size_t data = strlen(text), tar = 512 + 512 + 1024;
  unsigned char *t = calloc(1, tar);
  snprintf((char *)t, 100, "%s", name);
  memcpy(t + 100, "0000644", 8);
  memcpy(t + 108, "0000000", 8);
  memcpy(t + 116, "0000000", 8);
  snprintf((char *)t + 124, 12, "%011o", (unsigned)data);
  snprintf((char *)t + 136, 12, "%011o", 0u);
  memset(t + 148, ' ', 8);
  t[156] = (unsigned char)plain_type;
  memcpy(t + 257, "ustar", 6);
  memcpy(t + 263, "00", 2);
  unsigned sum = 0;
  for (int i = 0; i < 512; i++) {
    sum += t[i];
  }
  snprintf((char *)t + 148, 8, "%06o", sum);
  t[155] = ' ';
  memcpy(t + 512, text, data);
  unsigned char *g = malloc(10 + 5 + tar + 8);
  const unsigned char head[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
  memcpy(g, head, 10);
  g[10] = 1; /* one stored block, final */
  g[11] = tar & 0xff;
  g[12] = (tar >> 8) & 0xff;
  g[13] = ~tar & 0xff;
  g[14] = (~tar >> 8) & 0xff;
  memcpy(g + 15, t, tar);
  const uint32_t crc = daw_crc32(0, t, tar);
  for (int i = 0; i < 4; i++) {
    g[15 + tar + i] = (unsigned char)(crc >> (8 * i));
    g[19 + tar + i] = (unsigned char)(tar >> (8 * i));
  }
  free(t);
  *len = 23 + tar;
  return g;
}

static void outside(void) {
  char dir[300], err[512], path[400];
  size_t n;
  unsigned char *g = plain("top/inside.txt", "hello", &n);
  snprintf(dir, sizeof dir, "%s/plain", root);
  int ok = daw_pack_read_mem(g, n, dir, NULL, err, sizeof err);
  free(g);
  snprintf(path, sizeof path, "%s/inside.txt", dir);
  char *text = daw_file_text(path, 1 << 16, "", err, sizeof err);
  DAW_TEST_ASSERT(ok && text && !strcmp(text, "hello"),
                  "a plain one-member .tar.gz read (%s)", ok ? "" : err);
  free(text);

  static const char *const BAD[] = {"top/../../evil.txt", "/etc/evil.txt",
                                    "top/a/../../evil.txt"};
  for (int i = 0; i < 3; i++) {
    g = plain(BAD[i], "evil", &n);
    snprintf(dir, sizeof dir, "%s/bad%d", root, i);
    ok = daw_pack_read_mem(g, n, dir, NULL, err, sizeof err);
    free(g);
    DAW_TEST_ASSERT(!ok, "%s refused (%s)", BAD[i], err);
  }
  snprintf(path, sizeof path, "%s/evil.txt", root);
  struct stat s;
  DAW_TEST_ASSERT(stat(path, &s) != 0, "nothing written outside");
}

/* a pax record whose length ends before its text starts: nothing read
 * past it (under SAN=1) */
static void pax_short(void) {
  char dir[300], err[512] = "";
  size_t n;
  plain_type = 'x';
  unsigned char *g = plain("top/pax", "1 x", &n);
  plain_type = '0';
  snprintf(dir, sizeof dir, "%s/pax", root);
  const int ok = daw_pack_read_mem(g, n, dir, NULL, err, sizeof err);
  free(g);
  DAW_TEST_ASSERT(ok || err[0], "a pax record too short: no crash");
}

/* a package cut short opens as nothing, not as half a project */
static void cut_short(void) {
  char pkg[300], dir[300], json[400], part[400], err[512] = "";
  size_t n;
  unsigned char *g = plain("top/project.json", "{}", &n);
  snprintf(pkg, sizeof pkg, "%s/cut.tar.gz", root);
  FILE *f = fopen(pkg, "wb");
  DAW_TEST_ASSERT(f != NULL, "(a file to cut)");
  if (!f) {
    free(g);
    return;
  }
  fwrite(g, 1, n - 8, f); /* the gzip's check gone */
  fclose(f);
  const int ok = daw_pack_open_beside(pkg, dir, sizeof dir, err, sizeof err);
  snprintf(json, sizeof json, "%s/cut/project.json", root);
  snprintf(part, sizeof part, "%s/cut.part", root);
  struct stat s;
  DAW_TEST_ASSERT(!ok && stat(json, &s) != 0 && stat(part, &s) != 0,
                  "a package cut short leaves no project (%s)", err);
  f = fopen(pkg, "wb");
  if (f) {
    fwrite(g, 1, n, f);
    fclose(f);
  }
  free(g);
  DAW_TEST_ASSERT(daw_pack_open_beside(pkg, dir, sizeof dir, err, sizeof err) &&
                      stat(json, &s) == 0,
                  "the same whole opens beside it (%s)", err);
}

/* links: to a file, the file goes in; to a folder, refused -- it could take
 * the whole home, or never end */
#ifndef _WIN32 /* no symbolic links of ours to make there */
static void links(void) {
  char dir[300], pkg[300], link[320], err[512] = "";
  snprintf(dir, sizeof dir, "%s/linked", root);
  snprintf(pkg, sizeof pkg, "%s/linked.tar.gz", root);
  put("linked/project.json", "{}", 2);
  put("real/sample.wav", "abc", 3);
  snprintf(link, sizeof link, "%s/sample.wav", dir);
  char target[320];
  snprintf(target, sizeof target, "%s/real/sample.wav", root);
  DAW_PACK_STATS st;
  int r = symlink(target, link);
  DAW_TEST_ASSERT(!r && daw_pack_write(dir, pkg, &st, err, sizeof err) &&
                      st.files == 2,
                  "a link to a file: packed as the file (%s)", err);
  snprintf(link, sizeof link, "%s/lib", dir);
  snprintf(target, sizeof target, "%s/real", root);
  r = symlink(target, link);
  DAW_TEST_ASSERT(!r && !daw_pack_write(dir, pkg, &st, err, sizeof err) &&
                      strstr(err, "lib"),
                  "a link to a folder: refused, named (%s)", err);
}
#endif

int main(void) {
  snprintf(root, sizeof root, "/tmp/daw-pack-test-%d", (int)getpid());
  daw_os_mkdir(root, 0755);
  round_trip();
#ifndef _WIN32
  links();
#endif
  outside();
  pax_short();
  cut_short();
  rm_tree(root);
  return daw_test_summary();
}
