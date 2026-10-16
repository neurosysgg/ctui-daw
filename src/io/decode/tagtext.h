#ifndef MUS_PLAYER_TAGTEXT_H
#define MUS_PLAYER_TAGTEXT_H

#include <stddef.h>

/* A tag's text as UTF-8, for every reader -- the core's decoders and the
 * plugins alike, hence all inline: a plugin links none of the core.
 * What's kept (the index on disk, the screen) has to be valid UTF-8:
 * a tag that isn't is read as Windows-1252 (ID3's encoding 0 is
 * Latin-1 by the book, RIFF INFO and CUE sheets whatever the tagger's
 * code page was; 1252 is Latin-1 with printable 0x80-0x9F: the ’ and –
 * Windows taggers write), and a UTF-8 one is never cut mid-character. */

/* the length of the UTF-8 character s[0..n) starts with (1-4), or 0
 * when it isn't one: a stray byte, an overlong form, a surrogate, past
 * U+10FFFF, or cut off by n */
static inline size_t mus_utf8_char_len(const unsigned char *s, size_t n) {
  unsigned char c = s[0];
  if (c < 0x80) {
    return 1;
  }
  size_t len = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
  if (len == 0 || n < len) {
    return 0;
  }
  for (size_t k = 1; k < len; k++) {
    if ((s[k] & 0xC0) != 0x80) {
      return 0;
    }
  }
  if ((c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] >= 0xA0) || (c == 0xF0 && s[1] < 0x90) ||
      (c == 0xF4 && s[1] >= 0x90)) {
    return 0;
  }
  return len;
}

/* src's first len bytes, up to a NUL, into dst (cap bytes, at least 1)
 * as UTF-8: as they are when they're UTF-8 (a character cut off at the
 * very end of UTF-8 -- an older tool's truncation -- left out), else read as
 * Windows-1252; whole characters only, as many as fit. */
static inline void mus_tag_text(char *dst, size_t cap, const void *src, size_t len) {
  /* 0x80-0x9F; 0: unassigned in 1252, kept as the control it is */
  static const unsigned short CP1252[32] = {
      0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
      0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
      0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
  const unsigned char *s = src;
  size_t n = 0;
  while (n < len && s[n]) {
    n++;
  }
  size_t valid = 0, w;
  int wide = 0; /* a character of more than one byte seen */
  while (valid < n && (w = mus_utf8_char_len(s + valid, n - valid)) > 0) {
    valid += w;
    wide |= w > 1;
  }
  int utf8 = valid == n;
  if (!utf8 && wide && s[valid] >= 0xC2 && s[valid] <= 0xF4) {
    /* UTF-8 so far, then a lead byte and only continuations after it to
     * the end: cut off (without the UTF-8 before, "Caf\xe9" is Latin-1) */
    size_t want = s[valid] >= 0xF0 ? 4 : s[valid] >= 0xE0 ? 3 : 2, k = valid + 1;
    while (k < n && (s[k] & 0xC0) == 0x80) {
      k++;
    }
    utf8 = k == n && n - valid < want;
  }
  size_t out = 0;
  if (utf8) {
    while (out < valid) {
      w = mus_utf8_char_len(s + out, valid - out);
      if (w == 0 || w >= cap - out) {
        break;
      }
      for (size_t k = 0; k < w; k++) {
        dst[out + k] = (char)s[out + k];
      }
      out += w;
    }
  } else {
    for (size_t i = 0; i < n; i++) {
      unsigned cp = s[i] >= 0x80 && s[i] < 0xA0 && CP1252[s[i] - 0x80] ? CP1252[s[i] - 0x80]
                                                                        : s[i];
      w = cp < 0x80 ? 1 : cp < 0x800 ? 2 : 3;
      if (out + w >= cap) {
        break;
      }
      if (w == 1) {
        dst[out++] = (char)cp;
      } else if (w == 2) {
        dst[out++] = (char)(0xC0 | (cp >> 6));
        dst[out++] = (char)(0x80 | (cp & 0x3F));
      } else {
        dst[out++] = (char)(0xE0 | (cp >> 12));
        dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[out++] = (char)(0x80 | (cp & 0x3F));
      }
    }
  }
  dst[out] = '\0';
}

#endif
