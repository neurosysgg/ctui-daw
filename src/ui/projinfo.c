#include "projinfo.h"

#include <string.h>

const char *daw_ui_info_label(DAW_INFO f) {
  static const char *const LABELS[DAW_INFO_FIELDS] = {
      "Title", "Artist",  "Album",     "Genre", "Year",
      "Track", "Comment", "Copyright", "URL"};
  return (unsigned)f < DAW_INFO_FIELDS ? LABELS[f] : "";
}

int daw_ui_text_type(char *text, size_t cap, uint32_t ch) {
  if (ch < 0x20 || ch == 0x7f || (ch >= 0x80 && ch < 0xa0) ||
      (ch >= 0xd800 && ch < 0xe000) || ch > 0x10ffff) {
    return 0;
  }
  char u[4];
  size_t len;
  if (ch < 0x80) {
    u[0] = (char)ch;
    len = 1;
  } else if (ch < 0x800) {
    u[0] = (char)(0xc0 | ch >> 6);
    u[1] = (char)(0x80 | (ch & 0x3f));
    len = 2;
  } else if (ch < 0x10000) {
    u[0] = (char)(0xe0 | ch >> 12);
    u[1] = (char)(0x80 | (ch >> 6 & 0x3f));
    u[2] = (char)(0x80 | (ch & 0x3f));
    len = 3;
  } else {
    u[0] = (char)(0xf0 | ch >> 18);
    u[1] = (char)(0x80 | (ch >> 12 & 0x3f));
    u[2] = (char)(0x80 | (ch >> 6 & 0x3f));
    u[3] = (char)(0x80 | (ch & 0x3f));
    len = 4;
  }
  const size_t n = strlen(text);
  if (n + len + 1 > cap) {
    return 0;
  }
  memcpy(text + n, u, len);
  text[n + len] = '\0';
  return 1;
}

void daw_ui_text_back(char *text) {
  size_t n = strlen(text);
  while (n && ((unsigned char)text[n - 1] & 0xc0) == 0x80) {
    n--; /* a sequence's continuation bytes */
  }
  if (n) {
    n--;
  }
  text[n] = '\0';
}

static int blank(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

int daw_ui_info_set(DAW_HISTORY *h, DAW_PROJECT *p, DAW_INFO f,
                    const char *text) {
  if ((unsigned)f >= DAW_INFO_FIELDS) {
    return 0;
  }
  char t[DAW_UI_INFO_TEXT];
  while (blank(*text)) {
    text++;
  }
  size_t n = strlen(text);
  while (n && blank(text[n - 1])) {
    n--;
  }
  n = n < sizeof t - 1 ? n : sizeof t - 1;
  memcpy(t, text, n);
  t[n] = '\0';
  const char *now = p->info[f];
  if (n ? now && !strcmp(now, t) : !now) {
    return 0;
  }
  return daw_edit_name(h, &p->info[f], n ? t : NULL);
}
