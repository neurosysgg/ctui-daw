#include "midi.h"

#include <string.h>

/* a channel voice message (status 0x80-0xef) with its data bytes */
static int voice(uint8_t status, uint8_t data1, uint8_t data2, uint32_t offset,
                 DAW_MIDI_EVENT *event) {
  event->offset = offset;
  event->port = 0; /* the driver's to tag */
  event->channel = status & 0x0f;
  event->data1 = data1 & 0x7f;
  data2 &= 0x7f;

  switch (status >> 4) {
  case 0x8:
    event->kind = DAW_MIDI_NOTE_OFF;
    event->value = data2 / 127.0f;
    return 1;
  case 0x9:
    event->kind = data2 ? DAW_MIDI_NOTE_ON : DAW_MIDI_NOTE_OFF;
    event->value = data2 / 127.0f;
    return 1;
  case 0xa:
    event->kind = DAW_MIDI_POLY_PRESSURE;
    event->value = data2 / 127.0f;
    return 1;
  case 0xb:
    event->kind = DAW_MIDI_CC;
    event->value = data2 / 127.0f;
    return 1;
  case 0xc:
    event->kind = DAW_MIDI_PROGRAM;
    event->value = 0.0f;
    return 1;
  case 0xd:
    event->kind = DAW_MIDI_PRESSURE;
    event->data1 = 0;
    event->value = (data1 & 0x7f) / 127.0f;
    return 1;
  case 0xe:
    event->kind = DAW_MIDI_BEND;
    event->data1 = 0;
    event->value =
        (float)((int)((data1 & 0x7f) | (data2 << 7)) - 8192) / 8192.0f;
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

/* a SysEx's byte into `midi_in`'s message (the most past: kept counting,
 * over) */
static void sx_put(DAW_MIDI_IN *midi_in, uint8_t c) {
  if (midi_in->len < DAW_MIDI_SYSEX_MAX) {
    midi_in->buf[midi_in->len] = c;
  }

  else {
    midi_in->over = 1;
  }

  midi_in->len += midi_in->len < UINT32_MAX;
}

/* `midi_in`'s message ended (F7 put): an event, its bytes into `sysex` */
static size_t sx_end(DAW_MIDI_IN *midi_in, uint32_t offset, DAW_MIDI_EVENT *out,
                     size_t room, uint8_t *sysex, size_t cap, size_t *used) {
  const uint32_t len = midi_in->len;
  const int whole = !midi_in->over && room && sysex && *used + len <= cap;

  midi_in->len = 0;
  midi_in->over = 0;

  if (!whole) {
    return 0;
  }

  memcpy(sysex + *used, midi_in->buf, len);
  *out = (DAW_MIDI_EVENT){offset, DAW_MIDI_SYSEX, 0, 0, 0.0f, 0,
                          len,    sysex + *used};
  *used += len;

  return 1;
}

/* the bytes' messages: `midi_in` NULL, SysEx skipped (status alone carried) */
static size_t from_bytes(DAW_MIDI_IN *midi_in, uint8_t *status,
                         const uint8_t *bytes, size_t byte_len, uint32_t offset,
                         DAW_MIDI_EVENT *out, size_t max, uint8_t *sysex,
                         size_t cap, size_t *used) {
  size_t got = 0;
  size_t i = 0;
  uint8_t st = *status;

  while (i < byte_len) {
    uint8_t c = bytes[i];
    if (c >= 0xf8) {
      /* real-time: anywhere, changes nothing */
      i++;
      continue;
    }

    if (midi_in && midi_in->len) {
      /* inside a SysEx (begun here or before) */
      if (c < 0x80 || c == 0xf7) {
        sx_put(midi_in, c);
        i++;

        if (c == 0xf7) {
          got +=
              sx_end(midi_in, offset, &out[got], got < max, sysex, cap, used);
        }

        continue;
      }

      midi_in->len = 0; /* cut short by a status: dropped */
      midi_in->over = 0;
    }

    if (c == 0xf0) {
      st = 0;
      i++;

      if (midi_in) {
        sx_put(midi_in, c);
        continue;
      }

      while (i < byte_len && bytes[i] != 0xf7) {
        /* skipped to its end (or the buffer's) */
        i++;
      }

      i += i < byte_len;
      continue;
    }

    if (c >= 0xf1) {
      /* system common: cancels running status */
      static const uint8_t len[] = {0, 1, 2, 1, 0, 0, 0, 0};
      i += 1 + (size_t)len[c & 7];
      st = 0;
      continue;
    }

    if (c & 0x80) {
      st = c;
      i++;
    }

    else if (!st) {
      i++; /* data without a status */
      continue;
    }

    int bytes_at = data_bytes(st);
    uint8_t data[2] = {0, 0};
    int have = 0;

    while (have < bytes_at && i < byte_len) {
      if (bytes[i] >= 0xf8) {
        i++;
        continue;
      }

      if (bytes[i] & 0x80) {
        break; /* cut short: a new status */
      }

      data[have++] = bytes[i++];
    }

    if (have == bytes_at && got < max &&
        voice(st, data[0], data[1], offset, &out[got])) {
      got++;
    }
  }

  *status = st;
  return got;
}

size_t daw_midi_from_bytes(const uint8_t *bytes, size_t len, uint32_t offset,
                           uint8_t *status, DAW_MIDI_EVENT *out, size_t max) {
  return from_bytes(NULL, status, bytes, len, offset, out, max, NULL, 0, NULL);
}

size_t daw_midi_in_bytes(DAW_MIDI_IN *midi_in, const uint8_t *bytes, size_t len,
                         uint32_t offset, DAW_MIDI_EVENT *out, size_t max,
                         uint8_t *sysex, size_t cap, size_t *sx_used) {
  return from_bytes(midi_in, &midi_in->status, bytes, len, offset, out, max,
                    sysex, cap, sx_used);
}

/* a packet's words, by its type (the UMP spec's table) */
static size_t ump_words(uint32_t w0) {
  static const uint8_t SIZE[16] = {1, 1, 1, 2, 2, 4, 1, 1,
                                   2, 2, 2, 3, 3, 4, 4, 4};
  return SIZE[w0 >> 28];
}

/* a 7-bit SysEx packet (type 3) into `midi_in`'s message */
static size_t sysex7(DAW_MIDI_IN *midi_in, uint32_t w0, uint32_t w1,
                     uint32_t offset, DAW_MIDI_EVENT *out, size_t room,
                     uint8_t *sysex, size_t cap, size_t *used) {
  const uint32_t st = (w0 >> 20) & 0xf;
  const uint32_t idx = (w0 >> 16) & 0xf;
  const uint8_t data[6] = {(uint8_t)(w0 >> 8),  (uint8_t)w0,
                           (uint8_t)(w1 >> 24), (uint8_t)(w1 >> 16),
                           (uint8_t)(w1 >> 8),  (uint8_t)w1};

  if (st == 0 || st == 1) {
    /* complete, start: a new one */
    midi_in->len = 0;
    midi_in->over = 0;
    sx_put(midi_in, 0xf0);
  }

  else if (!midi_in->len || st > 3) {
    return 0; /* a continue or an end of none */
  }

  for (uint32_t i = 0; i < idx && i < 6; i++) {
    sx_put(midi_in, data[i] & 0x7f);
  }

  if (st == 0 || st == 3) {
    sx_put(midi_in, 0xf7);
    return sx_end(midi_in, offset, out, room, sysex, cap, used);
  }

  return 0;
}

static size_t from_ump(DAW_MIDI_IN *midi_in, const uint32_t *w, size_t count,
                       uint32_t offset, DAW_MIDI_EVENT *out, size_t max,
                       uint8_t *sysex, size_t cap, size_t *used) {
  size_t got = 0;
  for (size_t i = 0; i < count && got < max;) {
    uint32_t w0 = w[i];
    size_t len = ump_words(w0);

    if (i + len > count) {
      break;
    }

    uint8_t status = (uint8_t)(w0 >> 16);
    uint8_t data1 = (uint8_t)(w0 >> 8);

    if (w0 >> 28 == 0x3 && midi_in) {
      got += sysex7(midi_in, w0, w[i + 1], offset, &out[got], got < max, sysex,
                    cap, used);
    }

    else if (w0 >> 28 == 0x2) {
      got += (size_t)voice(status, data1, (uint8_t)w0, offset, &out[got]);
    }

    else if (w0 >> 28 == 0x4 && status >= 0x80) {
      /* MIDI 2.0: the same opcodes, their values wider in word 1 */
      uint32_t w1 = w[i + 1];
      DAW_MIDI_EVENT *event = &out[got];
      int ok = voice(status, data1, 0, offset, event);

      switch (status >> 4) {
      case 0x8:
        event->value = (w1 >> 16) / 65535.0f;
        break;
      case 0x9: /* velocity 0 is a note on here: the softest one */
        event->kind = DAW_MIDI_NOTE_ON;
        event->value = ((w1 >> 16) ? (w1 >> 16) : 1) / 65535.0f;
        break;
      case 0xa:
      case 0xb:
        event->value = (float)(w1 / 4294967295.0);
        break;
      case 0xc:
        event->data1 = (uint8_t)((w1 >> 24) & 0x7f);
        break;
      case 0xd:
        event->value = (float)(w1 / 4294967295.0);
        break;
      case 0xe:
        event->value = (float)(((double)w1 - 2147483648.0) / 2147483648.0);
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

size_t daw_midi_from_ump(const uint32_t *w, size_t count, uint32_t offset,
                         DAW_MIDI_EVENT *out, size_t max) {
  return from_ump(NULL, w, count, offset, out, max, NULL, 0, NULL);
}

size_t daw_midi_in_ump(DAW_MIDI_IN *midi_in, const uint32_t *w, size_t count,
                       uint32_t offset, DAW_MIDI_EVENT *out, size_t max,
                       uint8_t *sysex, size_t cap, size_t *sx_used) {
  return from_ump(midi_in, w, count, offset, out, max, sysex, cap, sx_used);
}

int daw_midi_sysex_ok(const uint8_t *bytes, size_t len) {
  if (len < 2 || len > DAW_MIDI_SYSEX_MAX || bytes[0] != 0xf0 ||
      bytes[len - 1] != 0xf7) {
    return 0;
  }

  for (size_t i = 1; i + 1 < len; i++) {
    if (bytes[i] & 0x80) {
      return 0;
    }
  }

  return 1;
}

size_t daw_midi_sysex_ump(const uint8_t *bytes, size_t len, uint32_t *w,
                          size_t max) {
  const int start = len && bytes[0] == 0xf0;
  const int end = len && bytes[len - 1] == 0xf7;
  const uint8_t *data = bytes + start;
  const size_t device_count =
      len - (size_t)start - (size_t)(end && len > (size_t)start);
  const size_t packets = device_count ? (device_count + 5) / 6 : 1;

  if (packets * 2 > max) {
    return 0;
  }

  for (size_t packet = 0; packet < packets; packet++) {
    const int first = packet == 0 && start;
    const int last = packet + 1 == packets && end;
    const uint32_t st = first && last ? 0 : first ? 1 : last ? 3 : 2;
    const size_t part =
        device_count - packet * 6 < 6 ? device_count - packet * 6 : 6;
    uint8_t x[6] = {0};

    memcpy(x, data + packet * 6, part);
    w[2 * packet] = 0x30000000u | st << 20 | (uint32_t)part << 16 |
                    (uint32_t)x[0] << 8 | x[1];
    w[2 * packet + 1] = (uint32_t)x[2] << 24 | (uint32_t)x[3] << 16 |
                        (uint32_t)x[4] << 8 | x[5];
  }

  return packets * 2;
}

/* --- RPN / NRPN coming in ------------------------------------------------ */

int daw_midi_param_in(DAW_MIDI_PARAM *midi_param, uint8_t cc, uint8_t v,
                      DAW_CTL_EVENT *event) {
  v &= 0x7f;
  switch (cc) {
  case 101:
  case 99:
    midi_param->msb[cc == 99] = v;
    midi_param->on = (uint8_t)(cc == 99 ? 2 : 1);
    midi_param->data = 0;
    return DAW_MIDI_PARAM_TAKEN;
  case 100:
  case 98:
    midi_param->lsb[cc == 98] = v;
    midi_param->on = (uint8_t)(cc == 98 ? 2 : 1);
    midi_param->data = 0;
    return DAW_MIDI_PARAM_TAKEN;
  case 6:
  case 38:
    break;
  default:
    return DAW_MIDI_PARAM_CC;
  }

  const int idx = midi_param->on - 1;
  if (idx < 0 || (midi_param->msb[idx] == 127 && midi_param->lsb[idx] == 127)) {
    return DAW_MIDI_PARAM_CC; /* none selected, or the null one */
  }

  uint16_t value;
  if (cc == 6) {
    midi_param->data = v;
    value = (uint16_t)(v << 7);
  }

  else {
    value = (uint16_t)(midi_param->data << 7 | v);
  }

  *event = (DAW_CTL_EVENT){
      .kind = (uint8_t)(idx ? DAW_EV_NRPN : DAW_EV_RPN),
      .number = (uint16_t)(midi_param->msb[idx] << 7 | midi_param->lsb[idx]),
      .value = (float)value / 16383.0f};
  return DAW_MIDI_PARAM_EVENT;
}

/* --- going out ------------------------------------------------------------ */

static uint8_t bits7(float value) {
  const float r = value * 127.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 127.0f ? 127 : (uint8_t)r;
}

static uint16_t bits14(float value) {
  const float r = value * 16383.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint16_t)r;
}

static DAW_MIDI_MSG msg(uint8_t status, uint8_t data1, uint8_t data2,
                        uint8_t len) {
  return (DAW_MIDI_MSG){
      len, {status, (uint8_t)(data1 & 0x7f), (uint8_t)(data2 & 0x7f)}};
}

size_t daw_midi_note_bytes(const DAW_NOTE_EVENT *event, uint8_t channel,
                           DAW_MIDI_MSG *out) {
  const uint8_t ch = channel & 0x0f;
  if (event->on == 1) {
    const uint8_t value = bits7(event->velocity);
    *out = msg((uint8_t)(0x90 | ch), event->pitch, value ? value : 1, 3);
    return 1;
  }

  if (event->on == 0) {
    const uint8_t value = bits7(event->velocity);
    *out = msg((uint8_t)(0x80 | ch), event->pitch, value ? value : 64, 3);
    return 1;
  }

  return 0;
}

size_t daw_midi_ctl_bytes(const DAW_CTL_EVENT *event, uint8_t channel,
                          DAW_MIDI_MSG *out) {
  const uint8_t cc = (uint8_t)(0xb0 | (channel & 0x0f));
  switch (event->kind) {
  case DAW_EV_CC: {
    if (event->number > 127) {
      return 0;
    }

    size_t count = 0;
    if (event->number == 6 || event->number == 38 || event->number == 96 ||
        event->number == 97) {
      /* a data entry of its own: the null RPN first */
      out[count++] = msg(cc, 101, 127, 3);
      out[count++] = msg(cc, 100, 127, 3);
    }

    out[count++] = msg(cc, (uint8_t)event->number, bits7(event->value), 3);
    return count;
  }

  case DAW_EV_CC14: {
    if (event->number > 31) {
      return 0;
    }

    const uint16_t value = bits14(event->value);
    out[0] = msg(cc, (uint8_t)event->number, (uint8_t)(value >> 7), 3);
    out[1] = msg(cc, (uint8_t)(event->number + 32), (uint8_t)value, 3);

    return 2;
  }

  case DAW_EV_RPN:
  case DAW_EV_NRPN: {
    if (event->number > 16383) {
      return 0;
    }

    const int rpn = event->kind == DAW_EV_RPN;
    const uint16_t value = bits14(event->value);

    out[0] = msg(cc, rpn ? 101 : 99, (uint8_t)(event->number >> 7), 3);
    out[1] = msg(cc, rpn ? 100 : 98, (uint8_t)event->number, 3);
    out[2] = msg(cc, 6, (uint8_t)(value >> 7), 3);
    out[3] = msg(cc, 38, (uint8_t)value, 3);

    return 4;
  }

  case DAW_EV_BEND: {
    const float r = event->value * 8192.0f + 8192.5f;
    const uint16_t value = r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint16_t)r;

    out[0] = msg((uint8_t)(0xe0 | (channel & 0x0f)), (uint8_t)value,
                 (uint8_t)(value >> 7), 3);
    return 1;
  }

  case DAW_EV_PRESSURE:
    out[0] = msg((uint8_t)(0xd0 | (channel & 0x0f)), bits7(event->value), 0, 2);
    return 1;
  case DAW_EV_POLY_PRESSURE:
    if (event->number > 127) {
      return 0;
    }

    out[0] = msg((uint8_t)(0xa0 | (channel & 0x0f)), (uint8_t)event->number,
                 bits7(event->value), 3);
    return 1;
  case DAW_EV_PROGRAM: {
    if (event->number > 127) {
      return 0;
    }

    size_t count = 0;
    if (event->id != DAW_EV_NO_BANK) {
      out[count++] = msg(cc, 0, (uint8_t)(event->id >> 7), 3);
      out[count++] = msg(cc, 32, (uint8_t)event->id, 3);
    }

    out[count++] =
        msg((uint8_t)(0xc0 | (channel & 0x0f)), (uint8_t)event->number, 0, 2);
    return count;
  }

  default:
    return 0;
  }
}

DAW_MIDI_MSG daw_midi_song_position(int64_t sixteenths) {
  const uint32_t value = sixteenths < 0       ? 0
                         : sixteenths > 16383 ? 16383
                                              : (uint32_t)sixteenths;
  return (DAW_MIDI_MSG){
      3,
      {DAW_MIDI_SONG_POSITION, (uint8_t)(value & 0x7f), (uint8_t)(value >> 7)}};
}

uint32_t daw_midi_ump_word(const uint8_t *bytes, uint8_t len) {
  if (len == 0 || len > 3 || bytes[0] < 0x80 || bytes[0] == 0xf0 ||
      bytes[0] == 0xf7) {
    return 0;
  }

  const uint32_t type = bytes[0] >= 0xf0 ? 0x10000000u : 0x20000000u;
  return type | (uint32_t)bytes[0] << 16 |
         (uint32_t)(len > 1 ? bytes[1] : 0) << 8 | (len > 2 ? bytes[2] : 0);
}
