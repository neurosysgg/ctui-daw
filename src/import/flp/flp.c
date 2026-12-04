/* The .flp's events read into a document (flp_internal.h's FLP_DOC):
 * FLhd, then FLdt's stream -- an id byte, then by its range a byte, a
 * u16, a u32 or a LEB128 length and that many bytes. State is
 * positional: event 64 starts a channel, 65 a pattern, 99 an
 * arrangement, 236 a mixer insert, and what follows is the last one's.
 * The layouts: notes/flp.md. */

#include "flp_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- bytes ------------------------------------------------------------ */

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static uint32_t u32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

static float f32(const uint8_t *p) {
  uint32_t v = u32(p);
  float f;
  memcpy(&f, &v, sizeof f);
  return f;
}

static double f64(const uint8_t *p) {
  const uint64_t v = (uint64_t)u32(p) | (uint64_t)u32(p + 4) << 32;
  double d;
  memcpy(&d, &v, sizeof d);
  return d;
}

/* --- the document's state ---------------------------------------------- */

int daw_flp_grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 8;
  void *g = realloc(*(void **)arr, c * elem);
  if (!g) {
    return 0;
  }
  *(void **)arr = g;
  *cap = c;
  return 1;
}

/* a line of the report; the same line again counts up */
void daw_flp_report(FLP_DOC *doc, const char *fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  for (size_t i = 0; i < doc->n_lines; i++) {
    if (strcmp(doc->lines[i].text, line) == 0) {
      doc->lines[i].n++;
      return;
    }
  }
  char *d = malloc(strlen(line) + 1);
  if (!d || !daw_flp_grow(&doc->lines, &doc->cap_lines, doc->n_lines,
                          sizeof *doc->lines)) {
    free(d);
    doc->failed = 1;
    return;
  }
  strcpy(d, line);
  doc->lines[doc->n_lines++] = (FLP_LINE){d, 1};
}

void daw_flp_doc_free(FLP_DOC *doc) {
  free(doc->version);
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    free(doc->info[i]);
  }
  for (size_t i = 0; i < doc->n_ch; i++) {
    free(doc->ch[i].name);
    free(doc->ch[i].sample);
    free(doc->ch[i].plugin);
    free(doc->ch[i].layer);
    free(doc->ch[i].points);
  }
  free(doc->ch);
  for (size_t i = 0; i < doc->n_pat; i++) {
    free(doc->pat[i].name);
    free(doc->pat[i].notes);
    free(doc->pat[i].autos);
  }
  free(doc->pat);
  free(doc->remotes);
  for (size_t i = 0; i < doc->n_live_gains; i++) {
    free(doc->live_gains[i].chans);
    free(doc->live_gains[i].ins);
  }
  free(doc->live_gains);
  free(doc->items);
  for (size_t i = 0; i < doc->n_markers; i++) {
    free(doc->markers[i].name);
  }
  free(doc->markers);
  for (int i = 0; i < FLP_MAX_TRACKS; i++) {
    free(doc->track_name[i]);
  }
  for (size_t i = 0; i < doc->n_lines; i++) {
    free(doc->lines[i].text);
  }
  free(doc->lines);
  for (int i = 0; doc->ins && i < FLP_MAX_INSERTS; i++) {
    free(doc->ins[i].name);
    for (int k = 0; k < FLP_SLOTS; k++) {
      free(doc->ins[i].slot[k].plugin);
      free(doc->ins[i].slot[k].name);
    }
  }
  free(doc->ins);
  free(doc->ins_name);
  free(doc->pending.plugin);
  free(doc->pending.name);
}

FLP_CHANNEL *daw_flp_channel(const FLP_DOC *doc, int num) {
  for (size_t i = 0; i < doc->n_ch; i++) {
    if (doc->ch[i].num == num) {
      return &doc->ch[i];
    }
  }
  return NULL;
}

void daw_flp_cid(const uint8_t *g, char out[33]) {
  /* Windows' GUID in memory: a u32 and two u16s little-endian, then 8
   * bytes; VST3's id is the bytes in reading order */
  const uint8_t b[16] = {g[3], g[2], g[1],  g[0],  g[5],  g[4],  g[7],  g[6],
                         g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]};
  for (int i = 0; i < 16; i++) {
    snprintf(out + 2 * i, 3, "%02X", b[i]);
  }
}

/* --- text ---------------------------------------------------------------- */

static void put_utf8(char *o, size_t *k, uint32_t c) {
  if (c < 0x80) {
    o[(*k)++] = (char)c;
  } else if (c < 0x800) {
    o[(*k)++] = (char)(0xc0 | c >> 6);
    o[(*k)++] = (char)(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    o[(*k)++] = (char)(0xe0 | c >> 12);
    o[(*k)++] = (char)(0x80 | (c >> 6 & 0x3f));
    o[(*k)++] = (char)(0x80 | (c & 0x3f));
  } else {
    o[(*k)++] = (char)(0xf0 | c >> 18);
    o[(*k)++] = (char)(0x80 | (c >> 12 & 0x3f));
    o[(*k)++] = (char)(0x80 | (c >> 6 & 0x3f));
    o[(*k)++] = (char)(0x80 | (c & 0x3f));
  }
}

/* the length of a valid UTF-8 sequence at p (n left), 0 if it isn't one */
static size_t utf8_len(const uint8_t *p, size_t n) {
  size_t len = p[0] < 0x80             ? 1
               : (p[0] & 0xe0) == 0xc0 ? 2
               : (p[0] & 0xf0) == 0xe0 ? 3
               : (p[0] & 0xf8) == 0xf0 ? 4
                                       : 0;
  if (!len || len > n || (len == 2 && p[0] < 0xc2)) {
    return 0;
  }
  for (size_t i = 1; i < len; i++) {
    if ((p[i] & 0xc0) != 0x80) {
      return 0;
    }
  }
  return len;
}

/* an event's text as UTF-8 (malloc'd; NULL out of memory): UTF-16LE from
 * FL 11 on, before it bytes -- UTF-8 where they're valid, else Latin-1.
 * Up to the first NUL, control characters dropped (lines: but line feeds,
 * a comment's). */
static char *text_as(FLP_DOC *doc, const uint8_t *p, size_t n, int wide,
                     int lines) {
  char *o = malloc(n * 2 + 1); /* a UTF-16 unit is at most 3, a pair 4 */
  int cr = 0;                  /* the last character a CR (lines) */
  if (!o) {
    doc->failed = 1;
    return NULL;
  }
  size_t k = 0;
  if (wide) {
    for (size_t i = 0; i + 1 < n; i += 2) {
      uint32_t c = u16(p + i);
      if (c == 0) {
        break;
      }
      if (c >= 0xd800 && c < 0xdc00 && i + 3 < n) {
        uint32_t lo = u16(p + i + 2);
        if (lo >= 0xdc00 && lo < 0xe000) {
          c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
          i += 2;
        } else {
          c = 0xfffd;
        }
      } else if (c >= 0xd800 && c < 0xe000) {
        c = 0xfffd;
      }
      if (lines && (c == '\r' || c == '\n')) { /* CR, LF, CR LF: one */
        c = c == '\n' && cr ? 0 : '\n';
        cr = c && u16(p + i) == '\r';
      } else {
        cr = 0;
      }
      if (c >= 0x20 || c == '\n') {
        put_utf8(o, &k, c);
      }
    }
  } else {
    for (size_t i = 0; i < n && p[i];) {
      size_t len = utf8_len(p + i, n - i);
      if (len) {
        if (lines && (p[i] == '\r' || p[i] == '\n')) {
          if (!(p[i] == '\n' && cr)) {
            o[k++] = '\n';
          }
          cr = p[i] == '\r';
        } else if (p[i] >= 0x20) {
          memcpy(o + k, p + i, len);
          k += len;
          cr = 0;
        }
        i += len;
      } else {
        put_utf8(o, &k, p[i++]);
      }
    }
  }
  o[k] = '\0';
  return o;
}

/* Windows-1252's 0x80-0x9f (0: unused there) */
static const uint16_t CP1252[32] = {
    0x20ac, 0,      0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017d, 0,
    0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0,      0x017e, 0x0178};

static int hex_digit(uint8_t h) {
  return h >= '0' && h <= '9'   ? h - '0'
         : h >= 'a' && h <= 'f' ? h - 'a' + 10
         : h >= 'A' && h <= 'F' ? h - 'A' + 10
                                : -1;
}

/* the deepest groups RTF's text is followed into (deeper: skipped) */
#define RTF_DEPTH 32

/* FL's comment as RTF (event 198, bytes: \ansicpg1252) as plain UTF-8
 * (malloc'd; NULL out of memory): the text, \par and \line as line ends,
 * \'hh as Windows-1252, \uN as its code point (the \ucN characters after
 * it skipped); a destination's group (the font and colour tables, \*\...,
 * \info, \pict) and every other control word left out. */
static char *rtf_text(FLP_DOC *doc, const uint8_t *p, size_t n) {
  static const char *const SKIP[] = {"fonttbl", "colortbl",  "stylesheet",
                                     "info",    "pict",      "header",
                                     "footer",  "listtable", "themedata"};
  char *o = malloc(n * 3 + 1);
  if (!o) {
    doc->failed = 1;
    return NULL;
  }
  size_t k = 0;
  int skip[RTF_DEPTH + 1] = {0}, depth = 0, start = 0, uc = 1, owed = 0;
  for (size_t i = 0; i < n && p[i];) {
    uint32_t c = 0; /* a character to put, 0 none */
    const uint8_t b = p[i];
    if (b == '{' || b == '}') {
      if (b == '{') { /* past the deepest: skipped */
        skip[depth < RTF_DEPTH ? depth + 1 : RTF_DEPTH] =
            depth < RTF_DEPTH ? skip[depth] : 1;
      }
      depth += b == '{' ? 1 : depth > 0 ? -1 : 0;
      start = b == '{';
      i++;
      continue;
    }
    const int lvl = depth < RTF_DEPTH ? depth : RTF_DEPTH;
    if (b == '\\' && i + 1 < n &&
        ((p[i + 1] | 0x20) >= 'a' && (p[i + 1] | 0x20) <= 'z')) {
      char word[16];
      size_t w = 0;
      for (i++; i < n && ((p[i] | 0x20) >= 'a' && (p[i] | 0x20) <= 'z'); i++) {
        word[w < sizeof word - 1 ? w++ : w] = (char)p[i];
      }
      word[w] = '\0';
      long arg = 0;
      int neg = i < n && p[i] == '-', has = 0;
      for (i += neg; i < n && p[i] >= '0' && p[i] <= '9'; i++) {
        arg = arg < 100000 ? arg * 10 + (p[i] - '0') : arg;
        has = 1;
      }
      arg = neg ? -arg : arg;
      if (i < n && p[i] == ' ') {
        i++;
      }
      for (size_t d = 0; start && d < sizeof SKIP / sizeof SKIP[0]; d++) {
        skip[lvl] |= !strcmp(word, SKIP[d]);
      }
      start = 0;
      if (!strcmp(word, "par") || !strcmp(word, "line")) {
        c = '\n';
      } else if (!strcmp(word, "tab")) {
        c = ' ';
      } else if (!strcmp(word, "uc") && has && arg >= 0 && arg < 8) {
        uc = (int)arg;
      } else if (!strcmp(word, "u") && has) {
        const long u = arg < 0 ? arg + 65536 : arg;
        c = u < 0 || u > 0x10ffff || (u >= 0xd800 && u < 0xe000) ? 0xfffd
                                                                 : (uint32_t)u;
        if (!skip[lvl] && c >= 0x20) {
          put_utf8(o, &k, c);
        }
        owed = uc;
        continue;
      }
      if (c && !skip[lvl]) {
        put_utf8(o, &k, c);
      }
      continue;
    }
    start = 0;
    if (b == '\\' && i + 1 < n) {
      const uint8_t e = p[i + 1];
      i += 2;
      if (e == '*') {
        skip[lvl] = 1;
        continue;
      }
      const int hi = i + 1 < n ? hex_digit(p[i]) : -1;
      const int lo = i + 1 < n ? hex_digit(p[i + 1]) : -1;
      if (e == '\'' && hi >= 0 && lo >= 0) {
        const uint32_t v = (uint32_t)(hi << 4 | lo);
        i += 2;
        c = v >= 0x80 && v < 0xa0 ? CP1252[v - 0x80] : v;
      } else if (e == '\\' || e == '{' || e == '}') {
        c = e;
      } else if (e == '\n' || e == '\r') {
        c = '\n';
      } else if (e == '~') {
        c = 0xa0;
      }
    } else {
      i++;
      c = b == '\r' || b == '\n' ? 0 : b; /* a byte past ASCII: Latin-1 */
    }
    if (c && owed > 0) {
      owed--; /* a \u's stand-in */
    } else if (c && !skip[lvl] && (c >= 0x20 || c == '\n')) {
      put_utf8(o, &k, c);
    }
  }
  o[k] = '\0';
  return o;
}

/* field set to t (malloc'd, taken; NULL leaves it) */
static void set_info(FLP_DOC *doc, DAW_INFO field, char *t) {
  if (t) {
    free(doc->info[field]);
    doc->info[field] = t;
  }
}

static char *text(FLP_DOC *doc, const uint8_t *p, size_t n) {
  return text_as(doc, p, n, doc->major >= 11 && n % 2 == 0, 0);
}

char *daw_flp_text16(FLP_DOC *doc, const uint8_t *p, size_t n) {
  return text_as(doc, p, n, 1, 0);
}

static void set_text(FLP_DOC *doc, char **dst, const uint8_t *p, size_t n) {
  char *t = text(doc, p, n);
  if (t) {
    free(*dst);
    *dst = t;
  }
}

/* --- the parts ------------------------------------------------------------ */

static FLP_CHANNEL *channel_start(FLP_DOC *doc, int num) {
  FLP_CHANNEL *c = daw_flp_channel(doc, num);
  if (c) {
    return c;
  }
  if (doc->n_ch == FLP_MAX_CHANNELS ||
      !daw_flp_grow(&doc->ch, &doc->cap_ch, doc->n_ch, sizeof *doc->ch)) {
    doc->failed = doc->n_ch < FLP_MAX_CHANNELS;
    return NULL;
  }
  c = &doc->ch[doc->n_ch++];
  *c = (FLP_CHANNEL){.num = num,
                     .type = -1,
                     .enabled = 1,
                     .root = 60,
                     .insert = -1,
                     .volume = FLP_UNSET,
                     .pan = FLP_UNSET};
  return c;
}

static FLP_PATTERN *pattern_start(FLP_DOC *doc, int num) {
  for (size_t i = 0; i < doc->n_pat; i++) {
    if (doc->pat[i].num == num) {
      return &doc->pat[i];
    }
  }
  if (!daw_flp_grow(&doc->pat, &doc->cap_pat, doc->n_pat, sizeof *doc->pat)) {
    doc->failed = 1;
    return NULL;
  }
  FLP_PATTERN *p = &doc->pat[doc->n_pat++];
  *p = (FLP_PATTERN){.num = num};
  return p;
}

/* a pattern's notes: 24 bytes each (FL 12 on), 20 before */
static void notes(FLP_DOC *doc, FLP_PATTERN *pat, const uint8_t *p, size_t n) {
  size_t rs = n % 24 == 0 ? 24 : n % 20 == 0 ? 20 : 0;
  if (!rs) {
    daw_flp_report(doc,
                   "a pattern's notes of an unknown size (%zu bytes): "
                   "left out",
                   n);
    return;
  }
  for (size_t at = 0; at + rs <= n; at += rs) {
    if (doc->n_notes == FLP_MAX_NOTES) {
      daw_flp_report(doc, "more than %u notes: the rest left out",
                     FLP_MAX_NOTES);
      return;
    }
    const uint8_t *r = p + at;
    FLP_NOTE e = {.pos = u32(r),
                  .flags = u16(r + 4),
                  .chan = u16(r + 6),
                  .len = u32(r + 8)};
    if (rs == 24) {
      e.key = u16(r + 12);
      e.fine = r[16];
      e.rel = r[18];
      e.pan = r[20];
      e.vel = r[21];
      e.mod_x = r[22];
      e.mod_y = r[23];
    } else {
      e.key = r[12];
      e.fine = r[13];
      e.rel = 64;
      e.pan = r[16];
      e.vel = r[17];
      e.mod_x = r[18];
      e.mod_y = r[19];
    }
    if (!daw_flp_grow(&pat->notes, &pat->cap_notes, pat->n_notes,
                      sizeof *pat->notes)) {
      doc->failed = 1;
      return;
    }
    pat->notes[pat->n_notes++] = e;
    doc->n_notes++;
  }
}

/* the playlist's items: 32 bytes (old), 60 (FL 20.99 on), 80 (FL 25.2
 * on), 88 (FL 26.1 on) -- the size the one where every item says the
 * pattern base */
static size_t item_size(const uint8_t *p, size_t n) {
  static const size_t sizes[] = {88, 80, 60, 32};
  for (int s = 0; s < 4; s++) {
    size_t rs = sizes[s];
    if (n % rs) {
      continue;
    }
    size_t k = 0;
    while (k < n && u16(p + k + 4) == FLP_PATTERN_BASE) {
      k += rs;
    }
    if (k == n) {
      return rs;
    }
  }
  return 0;
}

static void items(FLP_DOC *doc, const uint8_t *p, size_t n) {
  size_t rs = item_size(p, n);
  if (!rs) {
    if (n) {
      daw_flp_report(doc,
                     "playlist items of an unknown size (%zu bytes): "
                     "left out",
                     n);
    }
    return;
  }
  if (doc->arrangement != 0) {
    doc->other_items += n / rs;
    return;
  }
  for (size_t at = 0; at + rs <= n; at += rs) {
    if (doc->n_items == FLP_MAX_ITEMS) {
      daw_flp_report(doc, "more than %u playlist items: the rest left out",
                     FLP_MAX_ITEMS);
      return;
    }
    const uint8_t *r = p + at;
    FLP_ITEM it = {.pos = u32(r),
                   .item = u16(r + 6),
                   .len = u32(r + 8),
                   .track = u32(r + 12),
                   .flags = u16(r + 18),
                   .start = u32(r + 24),
                   .end = u32(r + 28),
                   .volume = 1};
    if (rs >= 60) {
      it.more = 1;
      it.fade_in = f32(r + 36);
      it.fade_out = f32(r + 44);
      it.volume = f32(r + 52);
    }
    if (!daw_flp_grow(&doc->items, &doc->cap_items, doc->n_items,
                      sizeof *doc->items)) {
      doc->failed = 1;
      return;
    }
    doc->items[doc->n_items++] = it;
  }
}

/* an automation clip's points (234): a 21-byte header ending in their
 * count, then 24 bytes each -- the beats from the point before (f64), the
 * value (f64), the tension (f32), the shape (u16), two bytes more -- then
 * a footer. Times past what a project holds, or not numbers, end it. */
static void points(FLP_DOC *doc, FLP_CHANNEL *c, const uint8_t *p, size_t n) {
  if (n < 21) {
    return;
  }
  size_t count = u32(p + 17);
  if (count > (n - 21) / 24) {
    daw_flp_report(doc, "an automation clip's points cut short: read as far "
                        "as they go");
    count = (n - 21) / 24;
  }
  FLP_APOINT *pts = count ? malloc(count * sizeof *pts) : NULL;
  if (count && !pts) {
    doc->failed = 1;
    return;
  }
  double at = 0;
  size_t k = 0;
  for (; k < count; k++) {
    const uint8_t *r = p + 21 + k * 24;
    const double d = f64(r), v = f64(r + 8);
    const float t = f32(r + 16);
    if (!isfinite(d) || d < 0 || at + d > 1e9 || !isfinite(v)) {
      daw_flp_report(doc, "an automation clip's points out of range: read as "
                          "far as they go");
      break;
    }
    at += d;
    pts[k] = (FLP_APOINT){.beat = at,
                          .value = v,
                          .tension = isfinite(t) ? t : 0,
                          .type = u16(r + 20)};
  }
  free(c->points);
  c->points = pts;
  c->n_points = k;
}

/* 227: what a clip moves -- 2 bytes, the clip's channel (u32), 2 bytes,
 * the target (u32), flags and smoothing */
static void remote(FLP_DOC *doc, const uint8_t *p, size_t n) {
  if (n < 12) {
    return;
  }
  if (!daw_flp_grow(&doc->remotes, &doc->cap_remotes, doc->n_remotes,
                    sizeof *doc->remotes)) {
    doc->failed = 1;
    return;
  }
  doc->remotes[doc->n_remotes++] =
      (FLP_REMOTE){.chan = (int)(u32(p + 2) & 0xffff), .target = u32(p + 8)};
}

/* 223: a pattern's recorded values, 12 bytes each (the position in
 * ticks, the target, the value) */
static void pattern_autos(FLP_DOC *doc, FLP_PATTERN *pat, const uint8_t *p,
                          size_t n) {
  for (size_t at = 0; at + 12 <= n; at += 12) {
    if (pat->n_autos == FLP_MAX_ITEMS) {
      return;
    }
    if (!daw_flp_grow(&pat->autos, &pat->cap_autos, pat->n_autos,
                      sizeof *pat->autos)) {
      doc->failed = 1;
      return;
    }
    pat->autos[pat->n_autos++] = (FLP_PAUTO){.pos = u32(p + at),
                                             .target = u32(p + at + 4),
                                             .value = (int32_t)u32(p + at + 8)};
  }
}

static FLP_MARKER *marker_add(FLP_DOC *doc, uint32_t v) {
  if (!daw_flp_grow(&doc->markers, &doc->cap_markers, doc->n_markers,
                    sizeof *doc->markers)) {
    doc->failed = 1;
    return NULL;
  }
  FLP_MARKER *m = &doc->markers[doc->n_markers++];
  *m = (FLP_MARKER){
      .pos = v & 0xffffff, .type = (int)(v >> 24), .num = 4, .den = 4};
  return m;
}

/* --- the events ------------------------------------------------------------
 */

/* --- the mixer -------------------------------------------------------- */

/* the inserts, made the first time they're wanted: every value unset */
static FLP_INSERT *inserts(FLP_DOC *doc) {
  if (!doc->ins) {
    doc->ins = calloc(FLP_MAX_INSERTS, sizeof *doc->ins);
    if (!doc->ins) {
      doc->failed = 1;
      return NULL;
    }
    for (int i = 0; i < FLP_MAX_INSERTS; i++) {
      FLP_INSERT *in = &doc->ins[i];
      in->volume = in->pan = in->separation = FLP_UNSET;
      in->flags = FLP_INSERT_ENABLED | FLP_INSERT_FX_ON;
      for (int k = 0; k < 3; k++) {
        static const int32_t freq[3] = {5777, 33145, 55825};
        in->eq_freq[k] = freq[k];
        in->eq_width[k] = 17500;
      }
      for (int k = 0; k < FLP_MAX_INSERTS; k++) {
        in->level[k] = FLP_UNSET;
      }
      for (int k = 0; k < FLP_SLOTS; k++) {
        in->slot[k].on = in->slot[k].mix = FLP_UNSET;
      }
    }
  }
  return doc->ins;
}

static void pending_clear(FLP_DOC *doc) {
  free(doc->pending.plugin);
  free(doc->pending.name);
  doc->pending = (FLP_SLOT){0};
}

/* 216 / 225: the controls' start values and their saved ones (216's
 * applied last: the parse's end), 12 bytes each (a u32, the
 * target, an i32). An insert's: FL 2025's targets (the high half 0x7000
 * + insert * 64 + slot; the low half 0x1fXX a parameter, 0x20XX a route
 * to insert XX), else the older ones (0x2000 + (insert + 128) * 64 +
 * slot; the low byte's top two bits: a slot's, a route to 0-63, to
 * 64-127, the insert's). A parameter: 0 a slot on, 1 its mix; 0xc0 the
 * volume, 0xc1 pan, 0xc2 stereo separation, 0xd0-0xd2 the EQ's levels,
 * 0xd8-0xda its frequencies, 0xe0-0xe2 its widths. */
static void init_values(FLP_DOC *doc, const uint8_t *p, size_t n) {
  for (size_t at = 0; at + 12 <= n; at += 12) {
    const uint32_t loc = u32(p + at + 4), hi = loc >> 16, lo = loc & 0xffff;
    const int32_t val = (int32_t)u32(p + at + 8);
    int ins, slot, param = -1, route = -1;
    if (hi >> 12 == 7) {
      ins = (int)((hi & 0xfff) >> 6);
      slot = (int)(hi & 0x3f);
      if (lo >> 8 == 0x1f) {
        param = (int)(lo & 0xff);
      } else if (lo >> 8 == 0x20) {
        route = (int)(lo & 0xff);
      } else {
        continue;
      }
    } else if (hi >> 13 == 1) {
      ins = (int)(hi >> 6) - 128;
      slot = (int)(hi & 0xf);
      const int byte = (int)(lo & 0xff), grp = byte >> 6;
      if (grp == 1 || grp == 2) {
        route = (byte & 0x3f) + (grp == 2 ? 64 : 0);
      } else {
        param = byte;
      }
    } else {
      continue;
    }
    if (ins < 0 || ins >= FLP_MAX_INSERTS || !inserts(doc)) {
      continue;
    }
    FLP_INSERT *in = &doc->ins[ins];
    if (route >= 0) {
      in->level[route] = val;
    } else if (param < 0xc0) {
      if (slot < FLP_SLOTS && param == 0) {
        in->slot[slot].on = val;
      } else if (slot < FLP_SLOTS && param == 1) {
        in->slot[slot].mix = val;
      }
    } else if (param == 0xc0) {
      in->volume = val;
    } else if (param == 0xc1) {
      in->pan = val;
    } else if (param == 0xc2) {
      in->separation = val;
    } else if (param >= 0xd0 && param <= 0xd2) {
      in->eq_level[param - 0xd0] = val;
    } else if (param >= 0xd8 && param <= 0xda) {
      in->eq_freq[param - 0xd8] = val;
    } else if (param >= 0xe0 && param <= 0xe2) {
      in->eq_width[param - 0xe0] = val;
    }
  }
}

/* an event past the first insert (236): the inserts, their slots and
 * routing */
static void mixer_event(FLP_DOC *doc, int *cur, int id, const uint8_t *p,
                        size_t n, uint32_t v) {
  FLP_INSERT *in = *cur >= 0 && doc->ins ? &doc->ins[*cur] : NULL;
  switch (id) {
  case 236:
    pending_clear(doc);
    if (doc->n_ins == FLP_MAX_INSERTS || !inserts(doc)) {
      *cur = -1;
      break;
    }
    *cur = doc->n_ins++;
    in = &doc->ins[*cur];
    in->stored = 1;
    free(in->name);
    in->name = doc->ins_name; /* its name came before it */
    doc->ins_name = NULL;
    in->color = doc->ins_color; /* ... and its colour */
    doc->ins_color = 0;
    if (n >= 8) {
      in->flags = u32(p + 4);
    }
    break;
  case 204:
    set_text(doc, &doc->ins_name, p, n);
    break;
  case 149:
    doc->ins_color = daw_flp_color(v);
    break;
  case 201:
    pending_clear(doc);
    set_text(doc, &doc->pending.plugin, p, n);
    break;
  case 203:
    set_text(doc, &doc->pending.name, p, n);
    break;
  case 213:
    doc->pending.state = p;
    doc->pending.state_len = n;
    break;
  case 98: /* the slot the plugin before it is in (FL 26.1 sets bit 8 on
            * some: the low byte's the slot) */
    if (in && doc->pending.plugin && (v & 0xff) < FLP_SLOTS) {
      FLP_SLOT *s = &in->slot[v & 0xff];
      free(s->plugin);
      free(s->name);
      const int32_t on = s->on, mix = s->mix;
      *s = doc->pending;
      s->on = on;
      s->mix = mix;
      s->used = 1;
      doc->pending = (FLP_SLOT){0};
    }
    pending_clear(doc);
    break;
  case 235:
    for (size_t k = 0; in && k < n && k < FLP_MAX_INSERTS; k++) {
      in->route[k] = p[k] != 0;
    }
    break;
  default:
    break;
  }
}

typedef struct {
  int ins;          /* the insert mixer events go to (-1 none) */
  FLP_CHANNEL *ch;  /* the channel events go to (NULL none) */
  FLP_PATTERN *pat; /* the pattern's */
  FLP_MARKER *mark; /* the last marker (NULL: not the first arrangement's) */
  int first_arr;    /* the first arrangement's number (-1 none yet) */
  int track; /* the first arrangement's playlist track being named (-1) */
  /* 216's records, applied after everything (below) */
  const uint8_t *init[8];
  size_t n_init[8], inits;
} STATE;

/* a channel's event (one with ch set, before the mixer) */
static void channel_event(FLP_DOC *doc, FLP_CHANNEL *c, int id,
                          const uint8_t *p, size_t n, uint32_t v) {
  switch (id) {
  case 0:
    c->enabled = v != 0;
    break;
  case 21:
    c->type = (int)v;
    break;
  case 22: /* its insert before FL 25 (104 since) */
    c->insert = (int)v;
    break;
  case 104:
    c->insert = (int)v;
    break;
  case 128:
    c->color = daw_flp_color(v);
    break;
  case 70:
    c->fx_flags = v;
    break;
  case 219: /* pan, volume, pitch, ... */
    if (n >= 8) {
      c->pan = (int32_t)u32(p);
      c->volume = (int32_t)u32(p + 4);
    }
    break;
  case 94:
    if (daw_flp_grow(&c->layer, &c->cap_layer, c->n_layer, sizeof *c->layer)) {
      c->layer[c->n_layer++] = (int)v;
    } else {
      doc->failed = 1;
    }
    break;
  case 135:
    c->root = v < 128 ? (int)v : 60;
    break;
  case 143:
    c->sample_flags = v;
    break;
  case 196:
    set_text(doc, &c->sample, p, n);
    break;
  case 201:
    set_text(doc, &c->plugin, p, n);
    break;
  case 203:
    set_text(doc, &c->name, p, n);
    break;
  case 213:
    c->state = p;
    c->state_len = n;
    break;
  case 215: /* the params block: its stretching (time, pitch, multiplier,
             * mode) */
    if (n >= 112) {
      c->stretched = u32(p + 96) || u32(p + 100) || u32(p + 104);
      c->time_float = doc->major >= 25;
      c->time = c->time_float ? f32(p + 96) : (float)u32(p + 96);
      c->pitch = (int32_t)u32(p + 100);
      c->mult = (int32_t)u32(p + 104);
      c->mode = (int32_t)u32(p + 108);
    }
    break;
  case 234:
    points(doc, c, p, n);
    break;
  case 218: /* envelopes in order: panning, volume, ... */
    if (++c->n_env == 2 && n >= 8) {
      c->vol_env = u32(p + 4) != 0;
    }
    break;
  default:
    break;
  }
}

static void event(FLP_DOC *doc, STATE *s, int id, const uint8_t *p, size_t n,
                  uint32_t v) {
  if (id == 236) {
    doc->mixer = 1;
    s->ch = NULL;
  }
  if (id == 216 && s->inits < sizeof s->init / sizeof *s->init) {
    s->init[s->inits] = p;
    s->n_init[s->inits++] = n;
    return;
  }
  if (id == 216 || id == 225) {
    init_values(doc, p, n);
    return;
  }
  if (doc->mixer) {
    mixer_event(doc, &s->ins, id, p, n, v);
    if (id == 236 || id == 204 || id == 201 || id == 203 || id == 213 ||
        id == 98 || id == 235) {
      return;
    }
  }
  switch (id) {
  case 194:
    set_info(doc, DAW_INFO_TITLE, text(doc, p, n));
    return;
  case 207:
    set_info(doc, DAW_INFO_ARTIST, text(doc, p, n));
    return;
  case 206:
    set_info(doc, DAW_INFO_GENRE, text(doc, p, n));
    return;
  case 197:
    set_info(doc, DAW_INFO_URL, text(doc, p, n));
    return;
  case 195:
    if (!doc->rtf_comment) {
      set_info(doc, DAW_INFO_COMMENT,
               text_as(doc, p, n, doc->major >= 11 && n % 2 == 0, 1));
    }
    return;
  case 198: {
    char *t = rtf_text(doc, p, n);
    size_t at = 0;
    while (t && t[at] && (t[at] == ' ' || t[at] == '\n')) {
      at++;
    }
    if (t && t[at]) {
      set_info(doc, DAW_INFO_COMMENT, t);
      doc->rtf_comment = 1;
    } else {
      free(t);
    }
    return;
  }
  case 199:
    if (!doc->version) {
      doc->version = text(doc, p, n);
      doc->major = doc->version ? atoi(doc->version) : 0;
    }
    return;
  case 156:
    doc->tempo = v / 1000.0;
    return;
  case 66:
    doc->tempo_coarse = (int)v;
    return;
  case 93:
    doc->tempo_fine = (int)v;
    return;
  case 17:
    doc->num = (int)v;
    return;
  case 18:
    doc->den = (int)v;
    return;
  case 64:
    s->ch = doc->mixer ? NULL : channel_start(doc, (int)v);
    return;
  case 65:
    s->pat = pattern_start(doc, (int)v);
    return;
  case 224:
    if (s->pat) {
      notes(doc, s->pat, p, n);
    }
    return;
  case 193:
    if (s->pat) {
      set_text(doc, &s->pat->name, p, n);
    }
    return;
  case 223:
    if (s->pat) {
      pattern_autos(doc, s->pat, p, n);
    }
    return;
  case 227:
    remote(doc, p, n);
    return;
  case 99:
    doc->n_arrangements++;
    if (s->first_arr < 0) {
      s->first_arr = (int)v;
    }
    doc->arrangement = (int)v == s->first_arr ? 0 : 1;
    s->mark = NULL;
    s->track = -1;
    return;
  case 238: /* a playlist track's settings: its row first */
    s->track = doc->arrangement == 0 && n >= 4 && u32(p) < FLP_MAX_TRACKS
                   ? (int)u32(p)
                   : -1;
    return;
  case 239:
    if (s->track >= 0) {
      set_text(doc, &doc->track_name[s->track], p, n);
    }
    return;
  case 233:
    items(doc, p, n);
    return;
  case 148: /* a marker: the first arrangement's (not a pattern's) */
    s->mark = doc->arrangement == 0 ? marker_add(doc, v) : NULL;
    return;
  case 205:
    if (s->mark) {
      set_text(doc, &s->mark->name, p, n);
    }
    return;
  case 33:
    if (s->mark) {
      s->mark->num = (int)v;
    }
    return;
  case 34:
    if (s->mark) {
      s->mark->den = (int)v;
    }
    return;
  default:
    break;
  }
  if (s->ch && !doc->mixer) {
    channel_event(doc, s->ch, id, p, n, v);
  }
}

uint32_t daw_flp_color(uint32_t v) {
  return (v & 0xffu) << 16 | (v & 0xff00u) | (v >> 16 & 0xffu) | DAW_COLOR_SET;
}

int daw_flp_read(FLP_DOC *doc, const uint8_t *b, size_t n, char *err,
                 size_t errlen) {
  doc->arrangement = -1;
  doc->num = doc->den = 4;
  if (n < 14 || memcmp(b, "FLhd", 4) != 0 || u32(b + 4) < 6) {
    snprintf(err, errlen, "not an FL Studio project (no FLhd)");
    return 0;
  }
  doc->ppq = u16(b + 12);
  if (doc->ppq < 1) {
    snprintf(err, errlen, "an FL Studio project of %d ticks a beat", doc->ppq);
    return 0;
  }
  /* the chunks after the header: FLdt the events, others skipped */
  size_t at = 8 + (size_t)u32(b + 4);
  while (at + 8 <= n && memcmp(b + at, "FLdt", 4) != 0) {
    at += 8 + (size_t)u32(b + at + 4);
  }
  if (at + 8 > n) {
    snprintf(err, errlen, "an FL Studio project with no events (no FLdt)");
    return 0;
  }
  size_t end = at + 8 + (size_t)u32(b + at + 4);
  if (end > n || end < at) {
    daw_flp_report(doc, "the file ends early: read as far as it goes");
    end = n;
  }
  STATE s = {.ins = -1, .first_arr = -1, .track = -1};
  size_t p = at + 8;
  while (p < end && !doc->failed) {
    int id = b[p++];
    size_t len;
    if (id < 64) {
      len = 1;
    } else if (id < 128) {
      len = 2;
    } else if (id < 192) {
      /* FL 25.2 on writes 172 near the top with 3 bytes, not 4: read as
       * 4, the rest slips a byte (notes/flp.md) */
      len = id == 172 ? 3 : 4;
    } else {
      len = 0;
      for (int shift = 0;; shift += 7) {
        if (p >= end || shift > 28) {
          daw_flp_report(doc, "the file ends early: read as far as it goes");
          p = end;
          break;
        }
        uint8_t c = b[p++];
        len |= (size_t)(c & 0x7f) << shift;
        if (c < 0x80) {
          break;
        }
      }
    }
    if (len > end - p) {
      if (p < end) {
        daw_flp_report(doc, "the file ends early: read as far as it goes");
      }
      break;
    }
    uint32_t v = 0;
    if (id < 192) {
      for (size_t k = 0; k < len; k++) {
        v |= (uint32_t)b[p + k] << (8 * k);
      }
    }
    event(doc, &s, id, b + p, len, v);
    p += len;
  }
  /* the colour most channels have: FL's default, a track coloured
   * only by another */
  for (size_t i = 0, best = 0; i < doc->n_ch; i++) {
    size_t same = 0;
    for (size_t k = 0; k < doc->n_ch; k++) {
      same += doc->ch[k].color == doc->ch[i].color;
    }
    if (same > best) {
      best = same;
      doc->ch_color = doc->ch[i].color;
    }
  }
  /* 216 holds the controls FL starts the song at -- an automated one's
   * first value, "init song with this position" -- 225 where they were
   * when saved (an automated master fader wherever the playhead left
   * it): the start wins, as FL plays and renders it */
  for (size_t i = 0; i < s.inits; i++) {
    init_values(doc, s.init[i], s.n_init[i]);
  }
  if (doc->failed) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  return 1;
}

/* --- the whole ---------------------------------------------------------- */

static char *report_text(const FLP_DOC *doc) {
  size_t len = 1;
  for (size_t i = 0; i < doc->n_lines; i++) {
    len += strlen(doc->lines[i].text) + 16;
  }
  char *t = malloc(len), *o = t;
  if (!t) {
    return NULL;
  }
  *o = '\0';
  for (size_t i = 0; i < doc->n_lines; i++) {
    const FLP_LINE *l = &doc->lines[i];
    o += l->n > 1 ? sprintf(o, "%s (%ux)\n", l->text, l->n)
                  : sprintf(o, "%s\n", l->text);
  }
  return t;
}

DAW_PROJECT *daw_flp_parse(const void *data, size_t n, uint32_t rate,
                           const DAW_FLP_FILES *files, char **report, char *err,
                           size_t errlen) {
  *report = NULL;
  FLP_DOC doc = {0};
  DAW_PROJECT *p = NULL;
  if (daw_flp_read(&doc, data, n, err, errlen)) {
    if (files && files->live) {
      daw_flp_live(&doc);
    }
    p = daw_flp_build(&doc, rate, files);
    char *text = p ? report_text(&doc) : NULL;
    if (!text) {
      daw_project_free(p);
      p = NULL;
      snprintf(err, errlen, "out of memory");
    }
    *report = text;
  }
  daw_flp_doc_free(&doc);
  return p;
}
