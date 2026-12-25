#ifndef DAW_PACK_H
#define DAW_PACK_H

#include <stddef.h>
#include <stdint.h>

/* A project packed (decided, session 90: FL's zipped package,
 * as a .tar.gz): NAME.tar.gz holding NAME/project.json, NAME/samples/,
 * NAME/plugins/ -- every file of the folder, its subfolders too.
 *
 * The tar is ustar (a pax header for a path past its 255 bytes); the
 * gzip comes in members of at most 512 KiB of the tar each (ctui's
 * deflate's cap), deflated where that's smaller, stored where not, each
 * member's deflated length in its header's extra field ("CD", 4 bytes:
 * BGZF's way) so a reader goes member by member in bounded memory. Any
 * tar and gzip read one. Read back: ours, and a plain one-member
 * .tar.gz (up to 1 GiB of tar); regular files and folders, nothing
 * outside the folder it goes into (no absolute paths, no "..", no
 * links). */

/* whether path is named as a package (.tar.gz, .tgz) */
int daw_pack_is(const char *path);

typedef struct {
  size_t files;
  uint64_t bytes;  /* the files' */
  uint64_t packed; /* the package's */
  size_t skipped;  /* unpacking: links and devices left out */
} DAW_PACK_STATS;

/* the folder dir packed into out (out.tmp first, then renamed), its
 * files under its own name; `stats` (NULL: not asked) what went in. 0 with
 * the reason in err. */
int daw_pack_write(const char *dir, const char *out, DAW_PACK_STATS *stats,
                   char *err, size_t errlen);

/* the package pkg unpacked into the folder dir (made; it must be empty
 * or not there), the package's own top folder dropped; `stats` what came out.
 * 0 with the reason in err (what it wrote so far left there). */
int daw_pack_read(const char *pkg, const char *dir, DAW_PACK_STATS *stats,
                  char *err, size_t errlen);

/* `len` bytes of a package's gzip read in memory into dir, as daw_pack_read
 * does with a file's: the fuzzer's way in */
int daw_pack_read_mem(const unsigned char *data, size_t len, const char *dir,
                      DAW_PACK_STATS *stats, char *err, size_t errlen);

/* where a package opened as a song unpacks (the cache's packages/, by
 * its path, size and time: daw_file_work_dir); 0 when it doesn't fit */
int daw_pack_work_dir(const char *path, char *buf, size_t cap);

/* a package as a song: unpacked into its work folder unless it already
 * is (a marker file says it finished), that folder into dir; 0 with the
 * reason in err */
int daw_pack_unpacked(const char *pkg, char *dir, size_t cap, char *err,
                      size_t errlen);

/* the folder beside a package, named after it ("a/b.tar.gz": "a/b") */
int daw_pack_beside(const char *pkg, char *dir, size_t cap);

/* a package to work on: the folder beside it, unpacked into first when
 * it isn't a project's yet; that folder into dir. 0 with the reason in
 * err. */
int daw_pack_open_beside(const char *pkg, char *dir, size_t cap, char *err,
                         size_t errlen);

#endif
