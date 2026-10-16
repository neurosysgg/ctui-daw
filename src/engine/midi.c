#include "midi.h"

/* a channel voice message (status 0x80-0xef) with its data bytes */
static int voice(uint8_t status, uint8_t d1, uint8_t d2, uint32_t offset,
                 DAW_MIDI_EVENT *ev) {
  ev->offset = offset;
  ev->channel = status & 0x0f;
  ev->data1 = d1 & 0x7f;
  d2 &= 0x7f;
  switch (status >> 4) {
  case 0x8:
    ev->kind = DAW_MIDI_NOTE_OFF;
    ev->value = d2 / 127.0f;
    return 1;
  case 0x9:
    ev->kind = d2 ? DAW_MIDI_NOTE_ON : DAW_MIDI_NOTE_OFF;
    ev->value = d2 / 127.0f;
    return 1;
  case 0xa:
    ev->kind = DAW_MIDI_POLY_PRESSURE;
    ev->value = d2 / 127.0f;
    return 1;
  case 0xb:
    ev->kind = DAW_MIDI_CC;
    ev->value = d2 / 127.0f;
    return 1;
  case 0xc:
    ev->kind = DAW_MIDI_PROGRAM;
    ev->value = 0.0f;
    return 1;
  case 0xd:
    ev->kind = DAW_MIDI_PRESSURE;
    ev->data1 = 0;
    ev->value = (d1 & 0x7f) / 127.0f;
    return 1;
  case 0xe:
    ev->kind = DAW_MIDI_BEND;
    ev->data1 = 0;
    ev->value = (float)((int)((d1 & 0x7f) | (d2 << 7)) - 8192) / 8192.0f;
    return 1;
  default:
    return 0;
  }
}

/* the data bytes a status takes */
static int data_bytes(uint8_t status) {
  uint8_t hi = status >> 4;
  return hi == 0xc || hi == 0xd ? 1 : 2;
}

size_t daw_midi_from_bytes(const uint8_t *b, size_t n, uint32_t offset,
                           uint8_t *status, DAW_MIDI_EVENT *out, size_t max) {
  size_t got = 0, i = 0;
  uint8_t st = *status;
  while (i < n) {
    uint8_t c = b[i];
    if (c >= 0xf8) { /* real-time: anywhere, changes nothing */
      i++;
      continue;
    }
    if (c == 0xf0) { /* SysEx to its end (or the buffer's) */
      while (i < n && b[i] != 0xf7) {
        i++;
      }
      i += i < n;
      st = 0;
      continue;
    }
    if (c >= 0xf1) { /* system common: cancels running status */
      static const uint8_t len[] = {0, 1, 2, 1, 0, 0, 0, 0};
      i += 1 + (size_t)len[c & 7];
      st = 0;
      continue;
    }
    if (c & 0x80) {
      st = c;
      i++;
    } else if (!st) {
      i++; /* data without a status */
      continue;
    }
    int k = data_bytes(st);
    uint8_t d[2] = {0, 0};
    int have = 0;
    while (have < k && i < n) {
      if (b[i] >= 0xf8) {
        i++;
        continue;
      }
      if (b[i] & 0x80) {
        break; /* cut short: a new status */
      }
      d[have++] = b[i++];
    }
    if (have == k && got < max && voice(st, d[0], d[1], offset, &out[got])) {
      got++;
    }
  }
  *status = st;
  return got;
}

/* a packet's words, by its type (the UMP spec's table) */
static size_t ump_words(uint32_t w0) {
  static const uint8_t SIZE[16] = {1, 1, 1, 2, 2, 4, 1, 1,
                                   2, 2, 2, 3, 3, 4, 4, 4};
  return SIZE[w0 >> 28];
}

size_t daw_midi_from_ump(const uint32_t *w, size_t n, uint32_t offset,
                         DAW_MIDI_EVENT *out, size_t max) {
  size_t got = 0;
  for (size_t i = 0; i < n && got < max;) {
    uint32_t w0 = w[i];
    size_t len = ump_words(w0);
    if (i + len > n) {
      break;
    }
    uint8_t status = (uint8_t)(w0 >> 16), d1 = (uint8_t)(w0 >> 8);
    if (w0 >> 28 == 0x2) {
      got += (size_t)voice(status, d1, (uint8_t)w0, offset, &out[got]);
    } else if (w0 >> 28 == 0x4 && status >= 0x80) {
      /* MIDI 2.0: the same opcodes, their values wider in word 1 */
      uint32_t w1 = w[i + 1];
      DAW_MIDI_EVENT *ev = &out[got];
      int ok = voice(status, d1, 0, offset, ev);
      switch (status >> 4) {
      case 0x8:
        ev->value = (w1 >> 16) / 65535.0f;
        break;
      case 0x9: /* velocity 0 is a note on here: the softest one */
        ev->kind = DAW_MIDI_NOTE_ON;
        ev->value = ((w1 >> 16) ? (w1 >> 16) : 1) / 65535.0f;
        break;
      case 0xa:
      case 0xb:
        ev->value = (float)(w1 / 4294967295.0);
        break;
      case 0xc:
        ev->data1 = (uint8_t)((w1 >> 24) & 0x7f);
        break;
      case 0xd:
        ev->value = (float)(w1 / 4294967295.0);
        break;
      case 0xe:
        ev->value = (float)(((double)w1 - 2147483648.0) / 2147483648.0);
        break;
      default:
        ok = 0;
        break;
      }
      got += (size_t)ok;
    }
    i += len;
  }
  return got;
}
