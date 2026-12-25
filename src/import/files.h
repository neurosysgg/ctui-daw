#ifndef DAW_FILES_H
#define DAW_FILES_H

#include <stddef.h>

/* Files as the importers keep them: read whole, written whole. */

/* a file's whole text (malloc'd, at most max bytes), or NULL with the
 * reason in err ("what" names it there: "a preset") */
char *daw_file_text(const char *path, size_t max, const char *what, char *err,
                    size_t errlen);

/* the same, any bytes: their number in *len (NULL not asked; a NUL
 * still after them) */
char *daw_file_bytes(const char *path, size_t max, size_t *len,
                     const char *what, char *err, size_t errlen);

/* every folder of path made (mkdir -p); 0 with errno set */
int daw_file_mkdirs(const char *path);

/* text written whole to path.tmp, then renamed over path: a crash
 * leaves the old one; 0 with the reason in err */
int daw_file_put(const char *path, const char *text, char *err, size_t errlen);
/* the same, len bytes of data */
int daw_file_write(const char *path, const void *data, size_t len, char *err,
                   size_t errlen);

/* src copied to dst (written whole, then renamed); 0 with the reason in
 * err */
int daw_file_copy(const char *src, const char *dst, char *err, size_t errlen);

/* whether two files hold the same bytes */
int daw_file_same(const char *path, const char *file_path);

/* whether path ends in ext (".wav", ".tar.gz"), any case, with more before
 * it */
int daw_file_has_ext(const char *path, const char *ext);

/* $XDG_CACHE_HOME/ctui-daw/KIND/NAME-HASH (else ~/.cache/...): where an
 * importer extracts path's files, NAME its file name less ext, HASH of
 * its path, size and time (the same file's again: the same folder); 0
 * when it doesn't fit or path can't be stat'ed */
int daw_file_work_dir(const char *path, const char *kind, const char *ext,
                      char *buf, size_t cap);

#endif
