#ifndef DAW_LIBRARY_H
#define DAW_LIBRARY_H

#include <stddef.h>
#include <stdint.h>

/* The library's scan (notes/daw-library.md, l3-l4): what recurs
 * through a folder of projects, worth keeping as a preset.
 *
 * Every track's chain of two devices or more, every rack and every device
 * -- and every run of 2 to 8 effects in a row on a track's chain, since
 * what recurs is often a part of chains that differ -- is hashed twice, as
 * Merkle trees of its children: exact (all that makes its sound: type, values,
 * keymap, the chains' settings -- no names, ids or sidechains) and shape (its
 * type, a plugin's id, its children's shapes; no values). Things of one shape
 * in two projects or more are a candidate, ranked by projects x log2(1 +
 * devices); its exact hashes are its variants. A candidate that only ever
 * appears inside one bigger, in as many projects, is left out (a run: one a
 * device longer).
 *
 * The hashes are kept per project in a cache file, by project.json's
 * mtime and size: a scan reads only what changed. */

typedef enum {
  DAW_LIB_TRACK, /* a track's chain */
  DAW_LIB_RACK,
  DAW_LIB_DEVICE,
  DAW_LIB_RUN, /* effects in a row on a track's chain: saved as a rack */
  DAW_LIB_KINDS,
} DAW_LIB_KIND;

typedef struct {
  const char *dir;  /* the project's folder (the library's) */
  const char *name; /* the track it's on (the library's) */
  /* where: project.h's daw_project_outline's: "3" a track, "3/0/1/2" a
   * device, a run's first */
  const char *at;
  int run; /* a run's devices in a row */
  uint64_t exact;
  size_t same; /* the uses of its variant */
} DAW_LIB_USE;

typedef struct {
  DAW_LIB_KIND kind;
  char *name;       /* the most common name that isn't "Insert 3" */
  const char *type; /* a device's or rack's type's name */
  uint64_t shape;
  int devices;
  size_t n_projects, n_variants;
  DAW_LIB_USE *uses; /* the most common variant's first */
  size_t n_uses;
  double score;
} DAW_LIB_CANDIDATE;

typedef struct DAW_LIB_NODES DAW_LIB_NODES;

typedef struct {
  DAW_LIB_CANDIDATE *c; /* best first */
  size_t n;
  size_t projects, read; /* the projects seen, those read (not cached) */
  DAW_LIB_NODES *nodes;
} DAW_LIBRARY;

/* the cache file: $XDG_CACHE_HOME/ctui-daw/library.json, else
 * ~/.cache/...; 0 without either */
int daw_library_cache(char *out, size_t cap);

/* the projects in root (a folder of them, one level of groups in it)
 * scanned, cache read and written (NULL: neither); NULL with the reason
 * in err. A project that won't read is left out. */
DAW_LIBRARY *daw_library_scan(const char *root, const char *cache, char *err,
                              size_t errlen);
void daw_library_free(DAW_LIBRARY *library);

/* --- what varies (library_vary.c) ----------------------------------------- */

/* one parameter of a macro: the slot-th device of the candidate (depth
 * first), its parameter's index */
typedef struct {
  uint32_t slot, param;
  float min, max, value; /* its range, and its most common value */
} DAW_LIB_TARGET;

/* parameters that move together across the candidate's uses: a macro */
typedef struct {
  char name[32];
  int pitch; /* notes: its targets a whole number of semitones apart */
  int semitones;
  size_t spread; /* the uses not at its most common value */
  DAW_LIB_TARGET *targets;
  size_t n_targets;
  size_t uses; /* those its most common value is at */
} DAW_LIB_MACRO;

typedef struct {
  DAW_LIB_MACRO *m; /* the most targets first */
  size_t n;
  size_t params, varying; /* the candidate's parameters, those that differ */
  size_t settled; /* what differs in hardly any use: left at the common value */
} DAW_LIB_VARY;

/* what varies through c's variants, each project read again; 0 with the
 * reason in err */
int daw_library_vary(const DAW_LIB_CANDIDATE *candidate, DAW_LIB_VARY *out,
                     char *err, size_t errlen);
void daw_library_vary_free(DAW_LIB_VARY *vary);

/* c's most common variant saved as a preset under dir -- its varying
 * parameters on macros (of its rack; else a rack made round the effects
 * they're on), the value each's most common -- as the file path says; a
 * line in warn for what didn't fit. 0 with the reason in err. */
int daw_library_save(const DAW_LIB_CANDIDATE *candidate,
                     const DAW_LIB_VARY *vary, const char *dir,
                     const char *name, char *path, size_t cap, char *err,
                     size_t errlen, char *warn, size_t warnlen);

#endif
