/* ctui's CTUI_BUF and ctui_json_quote for the Windows helper
 * (inc/json/json.h): the same bytes as ctui's buf.c and json.c. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json/json.h"

void ctui_buf_add(CTUI_BUF *buf, const char *text, size_t len) {
  if (buf->len + len + 1 > buf->cap) {
    size_t cap = buf->cap ? buf->cap : 256;
    while (cap < buf->len + len + 1) {
      cap *= 2;
    }

    char *cur = realloc(buf->s, cap);
    if (!cur) {
      return;
    }

    buf->s = cur;
    buf->cap = cap;
  }

  memcpy(buf->s + buf->len, text, len);
  buf->len += len;
  buf->s[buf->len] = 0;
}

void ctui_buf_printf(CTUI_BUF *buf, const char *fmt, ...) {
  char small[512];
  va_list args;
  va_start(args, fmt);
  int written = vsnprintf(small, sizeof small, fmt, args);

  va_end(args);
  if (written < 0) {
    return;
  }

  if ((size_t)written < sizeof small) {
    ctui_buf_add(buf, small, (size_t)written);
    return;
  }

  char *big = malloc((size_t)written + 1);
  if (!big) {
    return;
  }

  va_start(args, fmt);
  vsnprintf(big, (size_t)written + 1, fmt, args);
  va_end(args);
  ctui_buf_add(buf, big, (size_t)written);
  free(big);
}

/* one code point from `text`, its length: ctui_utf8_decode's (a broken or
 * overlong sequence U+FFFD, one byte) */
static int decode(const char *text, uint32_t *codepoint) {
  const unsigned char *bytes = (const unsigned char *)text;
  uint32_t c;
  int len;

  if (bytes[0] < 0x80) {
    *codepoint = bytes[0];
    return 1;
  }

  else if ((bytes[0] & 0xE0) == 0xC0) {
    c = bytes[0] & 0x1F;
    len = 2;
  }

  else if ((bytes[0] & 0xF0) == 0xE0) {
    c = bytes[0] & 0x0F;
    len = 3;
  }

  else if ((bytes[0] & 0xF8) == 0xF0) {
    c = bytes[0] & 0x07;
    len = 4;
  }

  else {
    *codepoint = 0xFFFD;
    return 1;
  }

  for (int i = 1; i < len; i++) {
    if ((bytes[i] & 0xC0) != 0x80) {
      *codepoint = 0xFFFD;
      return 1;
    }

    c = (c << 6) | (bytes[i] & 0x3F);
  }

  static const uint32_t min_for_len[] = {0, 0, 0x80, 0x800, 0x10000};
  if (c < min_for_len[len] || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
    *codepoint = 0xFFFD;
    return 1;
  }

  *codepoint = c;
  return len;
}

void ctui_json_quote(CTUI_BUF *buf, const char *text) {
  text = text ? text : "";
  ctui_buf_add(buf, "\"", 1);

  while (*text) {
    uint32_t codepoint;
    text += decode(text, &codepoint);

    if (codepoint == '"' || codepoint == '\\') {
      ctui_buf_printf(buf, "\\%c", (int)codepoint);
    }

    else if (codepoint >= 0x20 && codepoint < 0x7f) {
      char letter = (char)codepoint;
      ctui_buf_add(buf, &letter, 1);
    }

    else if (codepoint < 0x10000) {
      ctui_buf_printf(buf, "\\u%04x", (unsigned)codepoint);
    }

    else {
      codepoint -= 0x10000;
      ctui_buf_printf(buf, "\\u%04x\\u%04x",
                      0xd800 + (unsigned)(codepoint >> 10),
                      0xdc00 + (unsigned)(codepoint & 0x3ff));
    }
  }

  ctui_buf_add(buf, "\"", 1);
}
