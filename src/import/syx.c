#include "syx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/midi.h"
#include "files.h"

int daw_syx_parse(const uint8_t *bytes, size_t byte_len, DAW_SYX *out) {
  memset(out, 0, sizeof *out);
  if (byte_len == 0) {
    return 1;
  }

  out->bytes = malloc(byte_len);
  /* at most a message every two bytes */
  out->at = malloc((byte_len / 2 + 1) * sizeof *out->at);
  out->len = malloc((byte_len / 2 + 1) * sizeof *out->len);

  if (!out->bytes || !out->at || !out->len) {
    daw_syx_free(out);
    return 0;
  }

  size_t i = 0;
  while (i < byte_len) {
    if (bytes[i] != 0xf0) {
      out->skipped++;
      i++;
      continue;
    }

    size_t j = i + 1;
    while (j < byte_len && bytes[j] < 0x80) {
      j++;
    }

    if (j < byte_len && bytes[j] == 0xf7 && j + 1 - i <= DAW_MIDI_SYSEX_MAX) {
      const size_t len = j + 1 - i;
      memcpy(out->bytes + out->n_bytes, bytes + i, len);
      out->at[out->n] = out->n_bytes;
      out->len[out->n++] = len;
      out->n_bytes += len;
      i = j + 1;
    }

    else {
      out->dropped++;
      i = j < byte_len && bytes[j] == 0xf7 ? j + 1
                                           : j; /* the next status read again */
    }
  }

  return 1;
}

int daw_syx_read(const char *path, DAW_SYX *out, char *err, size_t errlen) {
  memset(out, 0, sizeof *out);
  size_t len = 0;
  char *text = daw_file_bytes(path, DAW_SYX_MAX, &len, "a .syx", err, errlen);

  if (!text) {
    return 0;
  }

  const int ok = daw_syx_parse((const uint8_t *)text, len, out);
  free(text);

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

void daw_syx_free(DAW_SYX *syx) {
  free(syx->bytes);
  free(syx->at);
  free(syx->len);
  memset(syx, 0, sizeof *syx);
}

int daw_syx_write(const char *path, const uint8_t *bytes, size_t len, char *err,
                  size_t errlen) {
  return daw_file_write(path, bytes, len, err, errlen);
}

void daw_syx_maker(const uint8_t *msg, size_t len, char *buf, size_t cap) {
  if (len < 3 || msg[0] != 0xf0) {
    snprintf(buf, cap, "%s", "");
  }

  else if (msg[1] == 0x00 && len >= 5) {
    snprintf(buf, cap, "00 %02X %02X", msg[2], msg[3]);
  }

  else {
    snprintf(buf, cap, "%02X", msg[1]);
  }
}
