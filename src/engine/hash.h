#ifndef DAW_HASH_H
#define DAW_HASH_H

#include <stddef.h>
#include <stdint.h>

/* FNV-1a, 64 bits: a render's bits pinned in a test, a cache's file name
 * from a path, a picture's key from what it's drawn from. Not for anything
 * an adversary picks. h starts at DAW_FNV_BASIS; a hash fed on goes on */
#define DAW_FNV_BASIS 0xcbf29ce484222325ull

static inline uint64_t daw_fnv(uint64_t hash, const void *ptr, size_t len) {
  const unsigned char *bytes = ptr;
  for (size_t i = 0; i < len; i++) {
    hash = (hash ^ bytes[i]) * 0x100000001b3ull;
  }

  return hash;
}

static inline uint64_t daw_fnv_str(uint64_t hash, const char *text) {
  for (; *text; text++) {
    hash = (hash ^ (unsigned char)*text) * 0x100000001b3ull;
  }

  return hash;
}

#endif
