/* A Standard MIDI File's chunks and events (smf.h): outside input, read
 * with every length checked against what's left (tools/fuzz/smf.c). */

#include "smf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/files.h"

static int grow(void *arr, size_t *cap, size_t need, size_t elem) {
  if (need <= *cap) {
    return 1;
  }
  size_t c = *cap ? *cap : 64;
  while (c < need) {
    c *= 2;
  }
  void *p = realloc(*(void **)arr, c * elem);
  if (!p) {
    return 0;
  }
  *(void **)arr = p;
  *cap = c;
  return 1;
}

static uint32_t be32(const uint8_t *b) {
  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 |
         b[3];
}

/* a variable-length quantity at *i (at most 4 bytes) before end; 0 when
 * it runs past it */
static int vlq(const uint8_t *b, size_t end, size_t *i, uint32_t *out) {
  uint32_t v = 0;
  for (int k = 0; k < 4; k++) {
    if (*i >= end) {
      return 0;
    }
    const uint8_t c = b[(*i)++];
    v = v << 7 | (c & 0x7f);
    if (!(c & 0x80)) {
      *out = v;
      return 1;
    }
  }
  *out = v; /* a fifth byte would be past the spec: taken as it is */
  return 1;
}

typedef struct {
  DAW_SMF *s;
  size_t events; /* the file's so far */
} READ;

/* the file's tick as DAW_PPQN's, rounded */
static int64_t ticks(const DAW_SMF *s, uint64_t t) {
  const uint64_t per = s->smpte ? (uint64_t)DAW_PPQN * 2 : DAW_PPQN;
  return (int64_t)((t * per + s->division / 2) / s->division);
}

static int put(READ *r, DAW_SMF_TRACK *t, DAW_SMF_EVENT ev) {
  if (!grow(&t->ev, &t->cap, t->n + 1, sizeof *t->ev)) {
    return 0;
  }
  t->ev[t->n++] = ev;
  r->events++;
  return 1;
}

/* data bytes into the pool: where they start, (size_t)-1 out of memory */
static size_t keep(DAW_SMF *s, const uint8_t *b, size_t n) {
  if (!grow(&s->bytes, &s->cap_bytes, s->n_bytes + n + 1, 1)) {
    return (size_t)-1;
  }
  memcpy(s->bytes + s->n_bytes, b, n);
  const size_t at = s->n_bytes;
  s->n_bytes += n;
  return at;
}

/* one track's chunk, b[0..n); 0 out of memory */
static int track(READ *r, const uint8_t *b, size_t n) {
  DAW_SMF *s = r->s;
  if (!grow(&s->tracks, &s->cap_tracks, s->n_tracks + 1,
            sizeof *s->tracks)) {
    return 0;
  }
  DAW_SMF_TRACK *t = &s->tracks[s->n_tracks++];
  memset(t, 0, sizeof *t);
  uint64_t at = 0;
  uint8_t running = 0;
  size_t i = 0;
  /* a SysEx sent in packets: its F0 event's index, the bytes so far */
  long open = -1;
  while (i < n) {
    uint32_t delta;
    if (!vlq(b, n, &i, &delta) || i >= n) {
      s->cut++;
      break;
    }
    at += delta;
    if (at > (uint64_t)DAW_SMF_TICKS || r->events >= DAW_SMF_EVENTS) {
      s->cut++;
      break;
    }
    const int64_t tick = ticks(s, at);
    if (tick > DAW_SMF_TICKS) { /* in DAW_PPQN, as it's kept */
      s->cut++;
      break;
    }
    uint8_t st = b[i];
    if (st == 0xff) { /* a meta */
      if (i + 2 > n) {
        s->cut++;
        break;
      }
      const uint8_t type = b[i + 1];
      i += 2;
      uint32_t len;
      if (!vlq(b, n, &i, &len) || len > n - i) {
        s->cut++;
        break;
      }
      const size_t k = keep(s, b + i, len);
      if (k == (size_t)-1 ||
          !put(r, t,
               (DAW_SMF_EVENT){tick, 0xff, type, 0, len, k})) {
        return 0;
      }
      i += len;
      if (type == DAW_SMF_META_END) {
        break;
      }
      continue;
    }
    if (st == 0xf0 || st == 0xf7) {
      i++;
      uint32_t len;
      if (!vlq(b, n, &i, &len) || len > n - i) {
        s->cut++;
        break;
      }
      running = 0;
      const uint8_t *d = b + i;
      i += len;
      if (st == 0xf0) {
        /* F0 and its data; the data's F7 ends it, else packets follow */
        const size_t k = keep(s, (const uint8_t[]){0xf0}, 1);
        if (k == (size_t)-1 || keep(s, d, len) == (size_t)-1 ||
            !put(r, t, (DAW_SMF_EVENT){tick, 0xf0, 0, 0, len + 1, k})) {
          return 0;
        }
        open = len && d[len - 1] == 0xf7 ? -1 : (long)t->n - 1;
      } else if (open >= 0 &&
                 t->ev[open].at + t->ev[open].len == s->n_bytes) {
        /* a packet of the open one: its bytes after the rest */
        if (keep(s, d, len) == (size_t)-1) {
          return 0;
        }
        t->ev[open].len += len;
        open = len && d[len - 1] == 0xf7 ? -1 : open;
      } else {
        s->skipped += len; /* an escape: bytes sent as they are */
      }
      continue;
    }
    if (st & 0x80) {
      if (st > 0xf0) { /* system common or real-time: no place here */
        i++;
        s->skipped++;
        continue;
      }
      running = st;
      i++;
    } else if (!running) {
      i++; /* a data byte with no status */
      s->skipped++;
      continue;
    } else {
      st = running;
    }
    const int two = (st & 0xf0) != 0xc0 && (st & 0xf0) != 0xd0;
    if (i + (two ? 2u : 1u) > n) {
      s->cut++;
      break;
    }
    const uint8_t d1 = b[i] & 0x7f, d2 = two ? b[i + 1] & 0x7f : 0;
    i += two ? 2 : 1;
    if (!put(r, t, (DAW_SMF_EVENT){tick, st, d1, d2, 0, 0})) {
      return 0;
    }
  }
  if (open >= 0) { /* never ended: not a message */
    t->ev[open].len = 0;
  }
  return 1;
}

int daw_smf_parse(const uint8_t *b, size_t n, DAW_SMF *out, char *err,
                  size_t errlen) {
  memset(out, 0, sizeof *out);
  if (n < 14 || memcmp(b, "MThd", 4)) {
    snprintf(err, errlen, "not a MIDI file");
    return 0;
  }
  const uint32_t hl = be32(b + 4);
  if (hl < 6 || hl > n - 8) {
    snprintf(err, errlen, "not a MIDI file (its header)");
    return 0;
  }
  out->format = b[8] << 8 | b[9];
  const uint16_t div = (uint16_t)(b[12] << 8 | b[13]);
  if (div & 0x8000) {
    const int fps = -(int8_t)(div >> 8);
    const int sub = div & 0xff;
    if ((fps != 24 && fps != 25 && fps != 29 && fps != 30) || !sub) {
      snprintf(err, errlen, "a MIDI file with a timing it can't have");
      return 0;
    }
    out->smpte = 1;
    out->division = (uint32_t)(fps == 29 ? 30 : fps) * (uint32_t)sub;
  } else {
    out->division = div;
  }
  if (out->format > 2 || !out->division) {
    snprintf(err, errlen, "a MIDI file of a kind it can't read (format %d)",
             out->format);
    return 0;
  }
  READ r = {out, 0};
  size_t at = 8 + hl;
  while (at + 8 <= n && out->n_tracks < DAW_SMF_TRACKS) {
    const uint32_t len = be32(b + at + 4);
    const size_t body = at + 8;
    const size_t have = len <= n - body ? len : n - body;
    if (!memcmp(b + at, "MTrk", 4)) {
      const size_t was = out->cut;
      if (!track(&r, b + body, have)) {
        snprintf(err, errlen, "out of memory");
        daw_smf_free(out);
        return 0;
      }
      out->cut += have < len && out->cut == was; /* once a track */
    }
    if (have < len) {
      break;
    }
    at = body + len;
  }
  if (!out->n_tracks) {
    snprintf(err, errlen, "a MIDI file with no tracks");
    daw_smf_free(out);
    return 0;
  }
  return 1;
}

int daw_smf_read(const char *path, DAW_SMF *out, char *err, size_t errlen) {
  memset(out, 0, sizeof *out);
  size_t n = 0;
  char *b = daw_file_bytes(path, DAW_SMF_MAX, &n, "a MIDI file", err, errlen);
  if (!b) {
    return 0;
  }
  const int ok = daw_smf_parse((const uint8_t *)b, n, out, err, errlen);
  free(b);
  return ok;
}

void daw_smf_free(DAW_SMF *s) {
  for (size_t i = 0; i < s->n_tracks; i++) {
    free(s->tracks[i].ev);
  }
  free(s->tracks);
  free(s->bytes);
  memset(s, 0, sizeof *s);
}

int daw_smf_is(const char *path) {
  return daw_file_has_ext(path, ".mid") || daw_file_has_ext(path, ".midi") ||
         daw_file_has_ext(path, ".smf") || daw_file_has_ext(path, ".kar");
}
