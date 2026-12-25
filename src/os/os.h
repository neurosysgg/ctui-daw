#ifndef DAW_OS_H
#define DAW_OS_H

/* The platform layer: what POSIX and Windows do differently, behind one set
 * of calls (os_posix.c, os_win.c: one of them is built). Paths are UTF-8 and
 * '/'-separated both ways: what comes back from here uses '/', and Windows
 * takes '/' as it takes '\'. On Windows the program's manifest sets UTF-8 as
 * the process's code page, so the C runtime's own calls (fopen, stat, open,
 * remove...) take UTF-8 as they are: only what they lack is here.
 * windows.h stays inside os_win.c: its names clash with ours. */

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

/* open()'s flag that keeps a descriptor out of a child process */
#ifdef _WIN32
#include <fcntl.h>
#define DAW_O_CLOEXEC O_NOINHERIT
#else
#define DAW_O_CLOEXEC O_CLOEXEC
#endif

/* mkdir(2): 0, else -1 and errno (EEXIST when it's there). mode is POSIX's
 * only */
int daw_os_mkdir(const char *path, unsigned mode);

/* lstat(2): a link's own entry, not where it points. Windows: stat (no links
 * of ours to tell apart) */
int daw_os_lstat(const char *path, struct stat *file_info);
/* whether an lstat'd entry is a symbolic link (never on Windows) */
int daw_os_is_link(const struct stat *file_info);
/* path's modification time, to the nanosecond where the system keeps it
 * (Windows' stat has whole seconds: its own call, 100 ns): 0, else -1 */
int daw_os_mtime(const char *path, struct timespec *out);
/* whether path_a and path_b are one file (stat's device and inode; Windows'
 * volume and file index: its stat has no inode). 0 when either can't be read
 * */
int daw_os_same_file(const char *path_a, const char *path_b);
/* path's modification (and access) time set to sec: 0, else -1 */
int daw_os_set_mtime(const char *path, int64_t sec);

/* fsync(2): fd's bytes on the disk (Windows: fd open for writing) */
int daw_os_fsync(int fd);
/* the file at path's bytes on the disk: 0, else -1 and errno */
int daw_os_fsync_path(const char *path);
/* a rename into dir made to last; no error when it can't be (not every
 * filesystem can, and Windows has no such call) */
void daw_os_sync_dir(const char *dir);
/* rename(2), replacing to if it's there (Windows' rename refuses) */
int daw_os_rename(const char *from, const char *to);
/* pread(2): `len` bytes at offset at; read only so (Windows moves the file's
 * position, POSIX doesn't) */
long daw_os_pread(int fd, void *buf, size_t len, int64_t at);

/* path made absolute, "." and ".." and (POSIX) links resolved: malloc'd, or
 * NULL and errno (realpath(path, NULL)) */
char *daw_os_realpath(const char *path);
/* whether path is absolute ("/x"; Windows also "C:/x", "//host/x") */
int daw_os_is_absolute(const char *path);
/* the running program's own file: 1 and its path in out, else 0 */
int daw_os_exe_path(char *out, size_t cap);

/* A folder's entries (opendir / readdir / closedir: mingw's own build
 * their paths in MAX_PATH; Windows' here takes long ones). An entry's
 * d_name is its name, "." and ".." among them as POSIX gives them */
#ifdef _WIN32
typedef struct {
  char d_name[1024]; /* 255 UTF-16 units at most, as UTF-8 */
} DAW_OS_DIRENT;
#else
#include <dirent.h>
typedef struct dirent DAW_OS_DIRENT;
#endif
typedef struct DAW_OS_DIR DAW_OS_DIR;
/* NULL and errno when it can't be read */
DAW_OS_DIR *daw_os_opendir(const char *path);
/* the next entry (valid until the next call), NULL at the end */
const DAW_OS_DIRENT *daw_os_readdir(DAW_OS_DIR *folder);
void daw_os_closedir(DAW_OS_DIR *folder);

/* the user's folders, ours under them not added: config (XDG_CONFIG_HOME,
 * ~/.config; %APPDATA%), data (XDG_DATA_HOME, ~/.local/share; %APPDATA%),
 * cache (XDG_CACHE_HOME, ~/.cache; %LOCALAPPDATA%), state (XDG_STATE_HOME,
 * ~/.local/state; %LOCALAPPDATA%). 1 and the folder in out, else 0 (no
 * HOME) */
typedef enum {
  DAW_OS_CONFIG,
  DAW_OS_DATA,
  DAW_OS_CACHE,
  DAW_OS_STATE,
} DAW_OS_FOLDER;
int daw_os_folder(DAW_OS_FOLDER which, char *out, size_t cap);
/* the user's home: $HOME; Windows %USERPROFILE% when there's no HOME. NULL
 * when neither is set */
const char *daw_os_home(void);

/* A wake: one thread tells another, waiting or in its event loop, that
 * something's there (eventfd; Windows: an event). Signals before a drain
 * count as one */
typedef struct DAW_OS_WAKE DAW_OS_WAKE;
/* NULL when the system has none to give */
DAW_OS_WAKE *daw_os_wake_new(void);
void daw_os_wake_free(DAW_OS_WAKE *wake);
/* from any thread */
void daw_os_wake_signal(DAW_OS_WAKE *wake);
/* the signals so far taken: not set until the next */
void daw_os_wake_drain(DAW_OS_WAKE *wake);
/* until it's signalled, at most ms (-1: no limit): 1 signalled, 0 not */
int daw_os_wake_wait(DAW_OS_WAKE *wake, int ms);
/* what an event loop watches: POSIX its fd (readable when signalled),
 * Windows its event's HANDLE */
intptr_t daw_os_wake_waitable(const DAW_OS_WAKE *wake);

/* whether the system has the library name (Windows: a DLL, loaded and kept:
 * one of ours linked to load at its first call; POSIX links its own: 1) */
int daw_os_has_library(const char *name);

/* memory aligned to align (a power of two), size any: free it with
 * daw_os_aligned_free, never free() (Windows' needs its own) */
void *daw_os_aligned_alloc(size_t align, size_t size);
void daw_os_aligned_free(void *ptr);

/* the machine's cores (physical, a core's threads counted once) and its
 * logical processors online; at least 1 each */
unsigned daw_os_cores(void);
unsigned daw_os_cpus(void);

/* strcasestr: needle in hay, ASCII letters' case ignored (os.c) */
char *daw_os_strcasestr(const char *hay, const char *needle);
/* memmem: needle's `len` bytes in hay's `needle_len`, NULL when they aren't
 * (os.c: not every C library has it) */
void *daw_os_memmem(const void *hay, size_t needle_len, const void *needle,
                    size_t len);

#endif
