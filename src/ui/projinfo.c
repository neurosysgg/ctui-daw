#include "projinfo.h"

#include <string.h>

const char *daw_ui_info_label(DAW_INFO info) {
  static const char *const LABELS[DAW_INFO_FIELDS] = {
      "Title", "Artist",  "Album",     "Genre", "Year",
      "Track", "Comment", "Copyright", "URL"};
  return (unsigned)info < DAW_INFO_FIELDS ? LABELS[info] : "";
}

int daw_ui_text_type(char *text, size_t cap, uint32_t ch) {
  if (ch < 0x20 || ch == 0x7f || (ch >= 0x80 && ch < 0xa0) ||
      (ch >= 0xd800 && ch < 0xe000) || ch > 0x10ffff) {
    return 0;
  }

  char glyph[4];
  size_t len;

  if (ch < 0x80) {
    glyph[0] = (char)ch;
    len = 1;
  }

  else if (ch < 0x800) {
    glyph[0] = (char)(0xc0 | ch >> 6);
    glyph[1] = (char)(0x80 | (ch & 0x3f));
    len = 2;
  }

  else if (ch < 0x10000) {
    glyph[0] = (char)(0xe0 | ch >> 12);
    glyph[1] = (char)(0x80 | (ch >> 6 & 0x3f));
    glyph[2] = (char)(0x80 | (ch & 0x3f));
    len = 3;
  }

  else {
    glyph[0] = (char)(0xf0 | ch >> 18);
    glyph[1] = (char)(0x80 | (ch >> 12 & 0x3f));
    glyph[2] = (char)(0x80 | (ch >> 6 & 0x3f));
    glyph[3] = (char)(0x80 | (ch & 0x3f));
    len = 4;
  }

  const size_t text_len = strlen(text);
  if (text_len + len + 1 > cap) {
    return 0;
  }

  memcpy(text + text_len, glyph, len);
  text[text_len + len] = '\0';
  return 1;
}

void daw_ui_text_back(char *text) {
  size_t len = strlen(text);
  while (len && ((unsigned char)text[len - 1] & 0xc0) == 0x80) {
    len--; /* a sequence's continuation bytes */
  }

  if (len) {
    len--;
  }

  text[len] = '\0';
}

static int blank(char letter) {
  return letter == ' ' || letter == '\t' || letter == '\n' || letter == '\r';
}

int daw_ui_info_set(DAW_HISTORY *history, DAW_PROJECT *project, DAW_INFO info,
                    const char *text) {
  if ((unsigned)info >= DAW_INFO_FIELDS) {
    return 0;
  }

  char title[DAW_UI_INFO_TEXT];
  while (blank(*text)) {
    text++;
  }

  size_t len = strlen(text);
  while (len && blank(text[len - 1])) {
    len--;
  }

  len = len < sizeof title - 1 ? len : sizeof title - 1;
  memcpy(title, text, len);
  title[len] = '\0';
  const char *now = project->info[info];

  if (len ? now && !strcmp(now, title) : !now) {
    return 0;
  }

  return daw_edit_name(history, &project->info[info], len ? title : NULL);
}
