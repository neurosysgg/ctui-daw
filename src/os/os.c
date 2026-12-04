/* The platform layer's calls that are the same on every platform (os.h). */
#include "os.h"

#include <string.h>

static int lower(unsigned char c) {
  return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

char *daw_os_strcasestr(const char *hay, const char *needle) {
  const size_t n = strlen(needle);
  for (; *hay; hay++) {
    size_t i = 0;
    while (i < n && hay[i] &&
           lower((unsigned char)hay[i]) == lower((unsigned char)needle[i])) {
      i++;
    }
    if (i == n) {
      return (char *)hay;
    }
  }
  return n ? NULL : (char *)hay;
}

void *daw_os_memmem(const void *hay, size_t n, const void *needle, size_t m) {
  const unsigned char *h = hay;
  if (!m) {
    return (void *)h;
  }
  for (size_t i = 0; i + m <= n; i++) {
    if (h[i] == *(const unsigned char *)needle && !memcmp(h + i, needle, m)) {
      return (void *)(h + i);
    }
  }
  return NULL;
}
