/* ctui's CTUI_BUF and ctui_json_quote for the Windows helper
 * (inc/json/json.h): the same bytes as ctui's buf.c and json.c. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json/json.h"

void ctui_buf_add(CTUI_BUF *b, const char *s, size_t n) {
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + n + 1) {
      cap *= 2;
    }
    char *p = realloc(b->s, cap);
    if (!p) {
      return;
    }
    b->s = p;
    b->cap = cap;
  }
  memcpy(b->s + b->len, s, n);
  b->len += n;
  b->s[b->len] = 0;
}

void ctui_buf_printf(CTUI_BUF *b, const char *fmt, ...) {
  char small[512];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(small, sizeof small, fmt, ap);
  va_end(ap);
  if (n < 0) {
    return;
  }
  if ((size_t)n < sizeof small) {
    ctui_buf_add(b, small, (size_t)n);
    return;
  }
  char *big = malloc((size_t)n + 1);
  if (!big) {
    return;
  }
  va_start(ap, fmt);
  vsnprintf(big, (size_t)n + 1, fmt, ap);
  va_end(ap);
  ctui_buf_add(b, big, (size_t)n);
  free(big);
}

/* one code point from s, its length: ctui_utf8_decode's (a broken or
 * overlong sequence U+FFFD, one byte) */
static int decode(const char *s, uint32_t *cp) {
  const unsigned char *u = (const unsigned char *)s;
  uint32_t c;
  int len;
  if (u[0] < 0x80) {
    *cp = u[0];
    return 1;
  } else if ((u[0] & 0xE0) == 0xC0) {
    c = u[0] & 0x1F;
    len = 2;
  } else if ((u[0] & 0xF0) == 0xE0) {
    c = u[0] & 0x0F;
    len = 3;
  } else if ((u[0] & 0xF8) == 0xF0) {
    c = u[0] & 0x07;
    len = 4;
  } else {
    *cp = 0xFFFD;
    return 1;
  }
  for (int i = 1; i < len; i++) {
    if ((u[i] & 0xC0) != 0x80) {
      *cp = 0xFFFD;
      return 1;
    }
    c = (c << 6) | (u[i] & 0x3F);
  }
  static const uint32_t min_for_len[] = {0, 0, 0x80, 0x800, 0x10000};
  if (c < min_for_len[len] || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
    *cp = 0xFFFD;
    return 1;
  }
  *cp = c;
  return len;
}

void ctui_json_quote(CTUI_BUF *b, const char *s) {
  s = s ? s : "";
  ctui_buf_add(b, "\"", 1);
  while (*s) {
    uint32_t cp;
    s += decode(s, &cp);
    if (cp == '"' || cp == '\\') {
      ctui_buf_printf(b, "\\%c", (int)cp);
    } else if (cp >= 0x20 && cp < 0x7f) {
      char c = (char)cp;
      ctui_buf_add(b, &c, 1);
    } else if (cp < 0x10000) {
      ctui_buf_printf(b, "\\u%04x", (unsigned)cp);
    } else {
      cp -= 0x10000;
      ctui_buf_printf(b, "\\u%04x\\u%04x", 0xd800 + (unsigned)(cp >> 10),
                      0xdc00 + (unsigned)(cp & 0x3ff));
    }
  }
  ctui_buf_add(b, "\"", 1);
}
