#ifndef DAW_LIBRARY_INTERNAL_H
#define DAW_LIBRARY_INTERNAL_H

#include <stdint.h>

#include "library.h"

/* the library's files' shared state (CLAUDE.md "Files"): library.c the
 * hashes, the cache and the candidates, library_vary.c what varies */

#define LIB_AT 64

/* one thing hashed in a project */
typedef struct {
  DAW_LIB_KIND kind;
  uint64_t exact, shape;
  uint64_t parent;  /* the shape of what it's in, 0 nothing kept */
  uint64_t parent2; /* a run's: the run a device further left */
  int run;          /* a run's devices in a row */
  int devices;
  char at[LIB_AT];
  char *name; /* its track's */
  char *type; /* a device's type's name; NULL a track's */
} LIB_NODE;

typedef struct {
  char *dir;
  int64_t mtime, size;
  LIB_NODE *nodes;
  size_t n_nodes;
} LIB_PROJECT;

#endif
