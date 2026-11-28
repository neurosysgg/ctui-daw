#include "midi.h"

/* a channel voice message (status 0x80-0xef) with its data bytes */
static int voice(uint8_t status, uint8_t d1, uint8_t d2, uint32_t offset,
                 DAW_MIDI_EVENT *ev) {
  ev->offset = offset;
  ev->port = 0; /* the driver's to tag */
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

/* --- going out ------------------------------------------------------------ */

static uint8_t bits7(float v) {
  const float r = v * 127.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 127.0f ? 127 : (uint8_t)r;
}

static uint16_t bits14(float v) {
  const float r = v * 16383.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint16_t)r;
}

static DAW_MIDI_MSG msg(uint8_t status, uint8_t d1, uint8_t d2, uint8_t len) {
  return (DAW_MIDI_MSG){len,
                        {status, (uint8_t)(d1 & 0x7f), (uint8_t)(d2 & 0x7f)}};
}

size_t daw_midi_note_bytes(const DAW_NOTE_EVENT *ev, uint8_t channel,
                           DAW_MIDI_MSG *out) {
  const uint8_t ch = channel & 0x0f;
  if (ev->on == 1) {
    const uint8_t v = bits7(ev->velocity);
    *out = msg((uint8_t)(0x90 | ch), ev->pitch, v ? v : 1, 3);
    return 1;
  }
  if (ev->on == 0) {
    const uint8_t v = bits7(ev->velocity);
    *out = msg((uint8_t)(0x80 | ch), ev->pitch, v ? v : 64, 3);
    return 1;
  }
  return 0;
}

size_t daw_midi_ctl_bytes(const DAW_CTL_EVENT *ev, uint8_t channel,
                          DAW_MIDI_MSG *out) {
  const uint8_t cc = (uint8_t)(0xb0 | (channel & 0x0f));
  switch (ev->kind) {
  case DAW_EV_CC:
    if (ev->number > 127) {
      return 0;
    }
    out[0] = msg(cc, (uint8_t)ev->number, bits7(ev->value), 3);
    return 1;
  case DAW_EV_CC14: {
    if (ev->number > 31) {
      return 0;
    }
    const uint16_t v = bits14(ev->value);
    out[0] = msg(cc, (uint8_t)ev->number, (uint8_t)(v >> 7), 3);
    out[1] = msg(cc, (uint8_t)(ev->number + 32), (uint8_t)v, 3);
    return 2;
  }
  case DAW_EV_RPN:
  case DAW_EV_NRPN: {
    if (ev->number > 16383) {
      return 0;
    }
    const int rpn = ev->kind == DAW_EV_RPN;
    const uint16_t v = bits14(ev->value);
    out[0] = msg(cc, rpn ? 101 : 99, (uint8_t)(ev->number >> 7), 3);
    out[1] = msg(cc, rpn ? 100 : 98, (uint8_t)ev->number, 3);
    out[2] = msg(cc, 6, (uint8_t)(v >> 7), 3);
    out[3] = msg(cc, 38, (uint8_t)v, 3);
    return 4;
  }
  case DAW_EV_BEND: {
    const float r = ev->value * 8192.0f + 8192.5f;
    const uint16_t v = r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint16_t)r;
    out[0] = msg((uint8_t)(0xe0 | (channel & 0x0f)), (uint8_t)v,
                 (uint8_t)(v >> 7), 3);
    return 1;
  }
  case DAW_EV_PRESSURE:
    out[0] = msg((uint8_t)(0xd0 | (channel & 0x0f)), bits7(ev->value), 0, 2);
    return 1;
  case DAW_EV_POLY_PRESSURE:
    if (ev->number > 127) {
      return 0;
    }
    out[0] = msg((uint8_t)(0xa0 | (channel & 0x0f)), (uint8_t)ev->number,
                 bits7(ev->value), 3);
    return 1;
  case DAW_EV_PROGRAM: {
    if (ev->number > 127) {
      return 0;
    }
    size_t n = 0;
    if (ev->id != DAW_EV_NO_BANK) {
      out[n++] = msg(cc, 0, (uint8_t)(ev->id >> 7), 3);
      out[n++] = msg(cc, 32, (uint8_t)ev->id, 3);
    }
    out[n++] =
        msg((uint8_t)(0xc0 | (channel & 0x0f)), (uint8_t)ev->number, 0, 2);
    return n;
  }
  default:
    return 0;
  }
}

DAW_MIDI_MSG daw_midi_song_position(int64_t n) {
  const uint32_t v = n < 0 ? 0 : n > 16383 ? 16383 : (uint32_t)n;
  return (DAW_MIDI_MSG){
      3, {DAW_MIDI_SONG_POSITION, (uint8_t)(v & 0x7f), (uint8_t)(v >> 7)}};
}

uint32_t daw_midi_ump_word(const uint8_t *b, uint8_t len) {
  if (len == 0 || len > 3 || b[0] < 0x80 || b[0] == 0xf0 || b[0] == 0xf7) {
    return 0;
  }
  const uint32_t type = b[0] >= 0xf0 ? 0x10000000u : 0x20000000u;
  return type | (uint32_t)b[0] << 16 | (uint32_t)(len > 1 ? b[1] : 0) << 8 |
         (len > 2 ? b[2] : 0);
}
