/* The platform layer's calls that are the same on every platform (os.h). */
#include "os.h"

#include <string.h>

static int lower(unsigned char letter) {
  return letter >= 'A' && letter <= 'Z' ? letter + ('a' - 'A') : letter;
}

char *daw_os_strcasestr(const char *hay, const char *needle) {
  const size_t needle_len = strlen(needle);
  for (; *hay; hay++) {
    size_t i = 0;
    while (i < needle_len && hay[i] &&
           lower((unsigned char)hay[i]) == lower((unsigned char)needle[i])) {
      i++;
    }

    if (i == needle_len) {
      return (char *)hay;
    }
  }

  return needle_len ? NULL : (char *)hay;
}

void *daw_os_memmem(const void *hay, size_t needle_len, const void *needle,
                    size_t len) {
  const unsigned char *h = hay;
  if (!len) {
    return (void *)h;
  }

  for (size_t i = 0; i + len <= needle_len; i++) {
    if (h[i] == *(const unsigned char *)needle && !memcmp(h + i, needle, len)) {
      return (void *)(h + i);
    }
  }

  return NULL;
}
