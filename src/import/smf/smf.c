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

  size_t new_cap = *cap ? *cap : 64;
  while (new_cap < need) {
    new_cap *= 2;
  }

  void *ptr = realloc(*(void **)arr, new_cap * elem);
  if (!ptr) {
    return 0;
  }

  *(void **)arr = ptr;
  *cap = new_cap;
  return 1;
}

static uint32_t be32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
         (uint32_t)bytes[2] << 8 | bytes[3];
}

/* a variable-length quantity at *i (at most 4 bytes) before end; 0 when
 * it runs past it */
static int vlq(const uint8_t *bytes, size_t end, size_t *i, uint32_t *out) {
  uint32_t value = 0;
  for (int k = 0; k < 4; k++) {
    if (*i >= end) {
      return 0;
    }

    const uint8_t c = bytes[(*i)++];
    value = value << 7 | (c & 0x7f);

    if (!(c & 0x80)) {
      *out = value;
      return 1;
    }
  }

  *out = value; /* a fifth byte would be past the spec: taken as it is */
  return 1;
}

typedef struct {
  DAW_SMF *s;
  size_t events; /* the file's so far */
} READ;

/* the file's tick as DAW_PPQN's, rounded */
static int64_t ticks(const DAW_SMF *smf, uint64_t ticks) {
  const uint64_t per = smf->smpte ? (uint64_t)DAW_PPQN * 2 : DAW_PPQN;
  return (int64_t)((ticks * per + smf->division / 2) / smf->division);
}

static int put(READ *the_read, DAW_SMF_TRACK *track, DAW_SMF_EVENT event) {
  if (!grow(&track->ev, &track->cap, track->n + 1, sizeof *track->ev)) {
    return 0;
  }

  track->ev[track->n++] = event;
  the_read->events++;
  return 1;
}

/* data bytes into the pool: where they start, (size_t)-1 out of memory */
static size_t keep(DAW_SMF *smf, const uint8_t *bytes, size_t len) {
  if (!grow(&smf->bytes, &smf->cap_bytes, smf->n_bytes + len + 1, 1)) {
    return (size_t)-1;
  }

  memcpy(smf->bytes + smf->n_bytes, bytes, len);
  const size_t at = smf->n_bytes;

  smf->n_bytes += len;
  return at;
}

/* one track's chunk, bytes[0..len); 0 out of memory */
static int track(READ *the_read, const uint8_t *bytes, size_t byte_len) {
  DAW_SMF *smf = the_read->s;
  if (!grow(&smf->tracks, &smf->cap_tracks, smf->n_tracks + 1,
            sizeof *smf->tracks)) {
    return 0;
  }

  DAW_SMF_TRACK *track = &smf->tracks[smf->n_tracks++];
  memset(track, 0, sizeof *track);
  uint64_t at = 0;
  uint8_t running = 0;
  size_t i = 0;
  /* a SysEx sent in packets: its F0 event's index, the bytes so far */
  long open = -1;

  while (i < byte_len) {
    uint32_t delta;
    if (!vlq(bytes, byte_len, &i, &delta) || i >= byte_len) {
      smf->cut++;
      break;
    }

    at += delta;
    if (at > (uint64_t)DAW_SMF_TICKS || the_read->events >= DAW_SMF_EVENTS) {
      smf->cut++;
      break;
    }

    const int64_t tick = ticks(smf, at);
    if (tick > DAW_SMF_TICKS) {
      /* in DAW_PPQN, as it's kept */
      smf->cut++;
      break;
    }

    uint8_t status = bytes[i];
    if (status == 0xff) {
      /* a meta */
      if (i + 2 > byte_len) {
        smf->cut++;
        break;
      }

      const uint8_t type = bytes[i + 1];
      i += 2;
      uint32_t len;

      if (!vlq(bytes, byte_len, &i, &len) || len > byte_len - i) {
        smf->cut++;
        break;
      }

      const size_t idx = keep(smf, bytes + i, len);
      if (idx == (size_t)-1 ||
          !put(the_read, track,
               (DAW_SMF_EVENT){tick, 0xff, type, 0, len, idx})) {
        return 0;
      }

      i += len;
      if (type == DAW_SMF_META_END) {
        break;
      }

      continue;
    }

    if (status == 0xf0 || status == 0xf7) {
      i++;
      uint32_t len;

      if (!vlq(bytes, byte_len, &i, &len) || len > byte_len - i) {
        smf->cut++;
        break;
      }

      running = 0;
      const uint8_t *data = bytes + i;

      i += len;
      if (status == 0xf0) {
        /* F0 and its data; the data's F7 ends it, else packets follow */
        const size_t idx = keep(smf, (const uint8_t[]){0xf0}, 1);
        if (idx == (size_t)-1 || keep(smf, data, len) == (size_t)-1 ||
            !put(the_read, track,
                 (DAW_SMF_EVENT){tick, 0xf0, 0, 0, len + 1, idx})) {
          return 0;
        }

        open = len && data[len - 1] == 0xf7 ? -1 : (long)track->n - 1;
      }

      else if (open >= 0 &&
               track->ev[open].at + track->ev[open].len == smf->n_bytes) {
        /* a packet of the open one: its bytes after the rest */
        if (keep(smf, data, len) == (size_t)-1) {
          return 0;
        }

        track->ev[open].len += len;
        open = len && data[len - 1] == 0xf7 ? -1 : open;
      }

      else {
        smf->skipped += len; /* an escape: bytes sent as they are */
      }

      continue;
    }

    if (status & 0x80) {
      if (status > 0xf0) {
        /* system common or real-time: no place here */
        i++;
        smf->skipped++;
        continue;
      }

      running = status;
      i++;
    }

    else if (!running) {
      i++; /* a data byte with no status */
      smf->skipped++;
      continue;
    }

    else {
      status = running;
    }

    const int two = (status & 0xf0) != 0xc0 && (status & 0xf0) != 0xd0;
    if (i + (two ? 2u : 1u) > byte_len) {
      smf->cut++;
      break;
    }

    const uint8_t data1 = bytes[i] & 0x7f;
    const uint8_t data2 = two ? bytes[i + 1] & 0x7f : 0;

    i += two ? 2 : 1;
    if (!put(the_read, track,
             (DAW_SMF_EVENT){tick, status, data1, data2, 0, 0})) {
      return 0;
    }
  }

  if (open >= 0) {
    /* never ended: not a message */
    track->ev[open].len = 0;
  }

  return 1;
}

int daw_smf_parse(const uint8_t *bytes, size_t byte_len, DAW_SMF *out,
                  char *err, size_t errlen) {
  memset(out, 0, sizeof *out);
  if (byte_len < 14 || memcmp(bytes, "MThd", 4)) {
    snprintf(err, errlen, "not a MIDI file");
    return 0;
  }

  const uint32_t hl = be32(bytes + 4);
  if (hl < 6 || hl > byte_len - 8) {
    snprintf(err, errlen, "not a MIDI file (its header)");
    return 0;
  }

  out->format = bytes[8] << 8 | bytes[9];
  const uint16_t div = (uint16_t)(bytes[12] << 8 | bytes[13]);

  if (div & 0x8000) {
    const int fps = -(int8_t)(div >> 8);
    const int sub = div & 0xff;

    if ((fps != 24 && fps != 25 && fps != 29 && fps != 30) || !sub) {
      snprintf(err, errlen, "a MIDI file with a timing it can't have");
      return 0;
    }

    out->smpte = 1;
    out->division = (uint32_t)(fps == 29 ? 30 : fps) * (uint32_t)sub;
  }

  else {
    out->division = div;
  }

  if (out->format > 2 || !out->division) {
    snprintf(err, errlen, "a MIDI file of a kind it can't read (format %d)",
             out->format);
    return 0;
  }

  READ the_read = {out, 0};
  size_t at = 8 + hl;

  while (at + 8 <= byte_len && out->n_tracks < DAW_SMF_TRACKS) {
    const uint32_t len = be32(bytes + at + 4);
    const size_t body = at + 8;
    const size_t have = len <= byte_len - body ? len : byte_len - body;

    if (!memcmp(bytes + at, "MTrk", 4)) {
      const size_t was = out->cut;
      if (!track(&the_read, bytes + body, have)) {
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
  size_t len = 0;
  char *text =
      daw_file_bytes(path, DAW_SMF_MAX, &len, "a MIDI file", err, errlen);

  if (!text) {
    return 0;
  }

  const int ok = daw_smf_parse((const uint8_t *)text, len, out, err, errlen);
  free(text);
  return ok;
}

void daw_smf_free(DAW_SMF *smf) {
  for (size_t i = 0; i < smf->n_tracks; i++) {
    free(smf->tracks[i].ev);
  }

  free(smf->tracks);
  free(smf->bytes);
  memset(smf, 0, sizeof *smf);
}

int daw_smf_is(const char *path) {
  return daw_file_has_ext(path, ".mid") || daw_file_has_ext(path, ".midi") ||
         daw_file_has_ext(path, ".smf") || daw_file_has_ext(path, ".kar");
}
