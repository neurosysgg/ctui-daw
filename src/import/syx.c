#include "syx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/midi.h"
#include "files.h"

int daw_syx_parse(const uint8_t *b, size_t n, DAW_SYX *out) {
  memset(out, 0, sizeof *out);
  if (n == 0) {
    return 1;
  }
  out->bytes = malloc(n);
  /* at most a message every two bytes */
  out->at = malloc((n / 2 + 1) * sizeof *out->at);
  out->len = malloc((n / 2 + 1) * sizeof *out->len);
  if (!out->bytes || !out->at || !out->len) {
    daw_syx_free(out);
    return 0;
  }
  size_t i = 0;
  while (i < n) {
    if (b[i] != 0xf0) {
      out->skipped++;
      i++;
      continue;
    }
    size_t j = i + 1;
    while (j < n && b[j] < 0x80) {
      j++;
    }
    if (j < n && b[j] == 0xf7 && j + 1 - i <= DAW_MIDI_SYSEX_MAX) {
      const size_t len = j + 1 - i;
      memcpy(out->bytes + out->n_bytes, b + i, len);
      out->at[out->n] = out->n_bytes;
      out->len[out->n++] = len;
      out->n_bytes += len;
      i = j + 1;
    } else {
      out->dropped++;
      i = j < n && b[j] == 0xf7 ? j + 1 : j; /* the next status read again */
    }
  }
  return 1;
}

int daw_syx_read(const char *path, DAW_SYX *out, char *err, size_t errlen) {
  memset(out, 0, sizeof *out);
  size_t n = 0;
  char *b = daw_file_bytes(path, DAW_SYX_MAX, &n, "a .syx", err, errlen);
  if (!b) {
    return 0;
  }
  const int ok = daw_syx_parse((const uint8_t *)b, n, out);
  free(b);
  if (!ok) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  if (out->n == 0) {
    snprintf(err, errlen, "no SysEx message in it");
    daw_syx_free(out);
    return 0;
  }
  return 1;
}

void daw_syx_free(DAW_SYX *s) {
  free(s->bytes);
  free(s->at);
  free(s->len);
  memset(s, 0, sizeof *s);
}

int daw_syx_write(const char *path, const uint8_t *b, size_t n, char *err,
                  size_t errlen) {
  return daw_file_write(path, b, n, err, errlen);
}

void daw_syx_maker(const uint8_t *msg, size_t len, char *buf, size_t cap) {
  if (len < 3 || msg[0] != 0xf0) {
    snprintf(buf, cap, "%s", "");
  } else if (msg[1] == 0x00 && len >= 5) {
    snprintf(buf, cap, "00 %02X %02X", msg[2], msg[3]);
  } else {
    snprintf(buf, cap, "%02X", msg[1]);
  }
}
