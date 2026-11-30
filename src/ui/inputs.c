#include "inputs.h"

#include <stdio.h>
#include <string.h>

/* in's channels a slot each (a channel already taken shares its slot):
 * 1 + each slot into slot[] (0 past them) */
static void patch_input(const DAW_INPUT *in, DAW_UI_PATCH *out, size_t *n,
                        size_t max, uint32_t slot[2]) {
  slot[0] = slot[1] = 0;
  const uint32_t chans = in->channels == 1 ? 1 : 2;
  for (uint32_t c = 0; in->source && c < chans; c++) {
    const uint32_t ch = in->channel + c;
    size_t k = 0;
    while (k < *n &&
           (out[k].channel != ch || strcmp(out[k].source, in->source))) {
      k++;
    }
    if (k == *n && *n < max) {
      out[(*n)++] = (DAW_UI_PATCH){in->source, ch};
    }
    slot[c] = k < *n ? (uint32_t)k + 1 : 0;
  }
  if (!slot[0]) {
    slot[1] = 0;
  }
}

static void patch_chain(DAW_CHAIN *c, DAW_UI_PATCH *out, size_t *n,
                        size_t max) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      patch_chain(daw_rack_inner(d, k), out, n, max);
    }
    d->in_slot[0] = d->in_slot[1] = 0;
    if (d->type->takes_audio) {
      patch_input(&d->audio_in, out, n, max, d->in_slot);
    }
  }
}

size_t daw_ui_patch(DAW_PROJECT *p, DAW_UI_PATCH *out, size_t max) {
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    t->slot[0] = t->slot[1] = -1;
    if (t->kind != DAW_TRACK_AUDIO || !t->input.source) {
      continue;
    }
    const uint32_t chans = t->input.channels == 1 ? 1 : 2;
    for (uint32_t c = 0; c < chans; c++) {
      const uint32_t ch = t->input.channel + c;
      size_t k = 0;
      while (k < n &&
             (out[k].channel != ch || strcmp(out[k].source, t->input.source))) {
        k++;
      }
      if (k == n && n < max) {
        out[n++] = (DAW_UI_PATCH){t->input.source, ch};
      }
      t->slot[c] = k < n ? (int)k : -1;
    }
    if (t->slot[0] < 0) {
      t->slot[1] = -1;
    }
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    patch_chain(&p->tracks[i]->chain, out, &n, max);
  }
  patch_chain(&p->master, out, &n, max);
  return n;
}

static void midi_chain(DAW_CHAIN *c, const char **out, size_t *n, size_t max) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      midi_chain(daw_rack_inner(d, k), out, n, max);
    }
    d->out_slot = 0;
    if (!d->type->sends_midi || !d->port) {
      continue;
    }
    size_t k = 0;
    while (k < *n && strcmp(out[k], d->port)) {
      k++;
    }
    if (k == *n && *n < max) {
      out[(*n)++] = d->port;
    }
    d->out_slot = k < *n ? (uint32_t)k + 1 : 0;
  }
}

size_t daw_ui_midi_patch(DAW_PROJECT *p, const char **out, size_t max,
                         uint32_t *clock) {
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    midi_chain(&p->tracks[i]->chain, out, &n, max);
  }
  midi_chain(&p->master, out, &n, max);
  *clock = 0;
  for (size_t c = 0; c < p->n_clock_ports; c++) {
    size_t k = 0;
    while (k < n && strcmp(out[k], p->clock_ports[c])) {
      k++;
    }
    if (k == n && n < max) {
      out[n++] = p->clock_ports[c];
    }
    *clock |= k < n && k < 32 ? 1u << k : 0;
  }
  return n;
}

void daw_ui_port_label(const DAW_DEVICE *d, const DAW_UI_PORT *ports, size_t n,
                       char *buf, size_t cap) {
  if (!d->port) {
    snprintf(buf, cap, "No port");
    return;
  }
  for (size_t i = 0; i < n; i++) {
    if (!strcmp(ports[i].name, d->port)) {
      snprintf(buf, cap, "%s", ports[i].desc);
      return;
    }
  }
  /* "TD-3:TD-3 MIDI 1": past the device's name, as the driver shows it */
  const char *c = strchr(d->port, ':');
  snprintf(buf, cap, "%s (not here)", c && c[1] ? c + 1 : d->port);
}

void daw_ui_input_channels(const DAW_INPUT *in, char *buf, size_t cap) {
  if (!in->source) {
    snprintf(buf, cap, "%s", "");
  } else if (in->channels == 1) {
    snprintf(buf, cap, "%u", in->channel + 1);
  } else {
    snprintf(buf, cap, "%u/%u", in->channel + 1, in->channel + 2);
  }
}

static const DAW_UI_SOURCE *source_of(const DAW_UI_SOURCE *src, size_t n,
                                      const char *name) {
  for (size_t i = 0; name && i < n; i++) {
    if (strcmp(src[i].name, name) == 0) {
      return &src[i];
    }
  }
  return NULL;
}

void daw_ui_input_label(const DAW_INPUT *in, const DAW_UI_SOURCE *src, size_t n,
                        char *buf, size_t cap) {
  if (!in->source) {
    snprintf(buf, cap, "%s", "No input");
    return;
  }
  char ch[24];
  daw_ui_input_channels(in, ch, sizeof ch);
  const DAW_UI_SOURCE *s = source_of(src, n, in->source);
  snprintf(buf, cap, "%s %s", ch, s ? s->desc : "(not here)");
}

static void choice(DAW_UI_INPUT_CHOICE *out, size_t *k, size_t max, int source,
                   uint32_t channel, uint32_t channels, const char *desc) {
  if (*k >= max) {
    return;
  }
  DAW_UI_INPUT_CHOICE *c = &out[(*k)++];
  c->source = source;
  c->channel = channel;
  c->channels = channels;
  if (source < 0) {
    snprintf(c->label, sizeof c->label, "%s", "No input");
  } else if (channels == 1) {
    snprintf(c->label, sizeof c->label, "%s: %u", desc, channel + 1);
  } else {
    snprintf(c->label, sizeof c->label, "%s: %u/%u", desc, channel + 1,
             channel + 2);
  }
}

size_t daw_ui_input_choices(const DAW_UI_SOURCE *src, size_t n,
                            DAW_UI_INPUT_CHOICE *out, size_t max) {
  size_t k = 0;
  choice(out, &k, max, -1, 0, 0, NULL);
  for (size_t i = 0; i < n; i++) {
    for (uint32_t c = 0; c + 1 < src[i].channels; c += 2) {
      choice(out, &k, max, (int)i, c, 2, src[i].desc);
    }
    for (uint32_t c = 0; c < src[i].channels; c++) {
      choice(out, &k, max, (int)i, c, 1, src[i].desc);
    }
  }
  return k;
}

size_t daw_ui_input_find(const DAW_UI_INPUT_CHOICE *c, size_t n,
                         const DAW_UI_SOURCE *src, const DAW_INPUT *in) {
  for (size_t k = 1; in->source && k < n; k++) {
    const uint32_t chans = in->channels == 1 ? 1 : 2;
    if (strcmp(src[c[k].source].name, in->source) == 0 &&
        c[k].channel == in->channel && c[k].channels == chans) {
      return k;
    }
  }
  return 0;
}

int daw_ui_input_default(const DAW_UI_SOURCE *src, size_t n,
                         DAW_UI_INPUT_CHOICE *out) {
  size_t at = 0;
  while (at < n && !src[at].is_default) {
    at++;
  }
  at = at < n ? at : 0;
  if (n == 0 || src[at].channels == 0) {
    return 0;
  }
  size_t k = 0;
  choice(out, &k, 1, (int)at, 0, src[at].channels > 1 ? 2 : 1, src[at].desc);
  return 1;
}

/* --- MIDI in (m3) ------------------------------------------------------- */

/* t's port is a port's (not every port, the keyboard or none) */
static int names_port(const DAW_TRACK *t) {
  return t->midi_in && strcmp(t->midi_in, DAW_MIDI_IN_KEYS) &&
         strcmp(t->midi_in, DAW_MIDI_IN_OFF);
}

size_t daw_ui_midi_in_patch(DAW_PROJECT *p, const char **out, size_t max) {
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    t->midi_slot = 0;
    if (t->kind != DAW_TRACK_MIDI || !names_port(t)) {
      continue;
    }
    size_t k = 0;
    while (k < n && strcmp(out[k], t->midi_in)) {
      k++;
    }
    if (k == n && n < max) {
      out[n++] = t->midi_in;
    }
    t->midi_slot = k < n ? (uint8_t)(k + 1) : 0;
  }
  return n;
}

static int hears_nothing(const DAW_TRACK *t) {
  return t->kind != DAW_TRACK_MIDI || t->frozen ||
         (t->midi_in && !strcmp(t->midi_in, DAW_MIDI_IN_OFF));
}

size_t daw_ui_midi_listen(const DAW_PROJECT *p, uint32_t selected,
                          DAW_ENGINE_LISTENER *out, size_t max) {
  int armed = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    armed |= p->tracks[i]->kind == DAW_TRACK_MIDI && p->tracks[i]->arm;
  }
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks && n < max; i++) {
    const DAW_TRACK *t = p->tracks[i];
    const int as_armed = t->arm || (!armed && t->id == selected);
    if (hears_nothing(t) || !(as_armed || t->monitor == DAW_MONITOR_IN)) {
      continue;
    }
    out[n++] =
        (DAW_ENGINE_LISTENER){t->id,
                              !t->midi_in    ? DAW_MIDI_PORT_ANY
                              : t->midi_slot ? t->midi_slot
                                             : DAW_MIDI_PORT_NONE,
                              t->midi_channel <= 16 ? t->midi_channel : 0,
                              t->monitor != DAW_MONITOR_OFF,
                              t->midi_mpe <= DAW_MPE_UPPER ? t->midi_mpe : 0,
                              t->mpe_bend};
  }
  return n;
}

int daw_ui_hears_keys(const DAW_PROJECT *p, const DAW_ENGINE_LISTENER *l) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->id == l->track_id) {
      return !t->midi_in || !strcmp(t->midi_in, DAW_MIDI_IN_KEYS);
    }
  }
  return 0;
}

size_t daw_ui_midi_rec(const DAW_PROJECT *p, uint32_t selected, uint32_t *out,
                       size_t max) {
  int any = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    any |= p->tracks[i]->arm;
  }
  size_t n = 0;
  for (size_t i = 0; i < p->n_tracks && n < max; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (!hears_nothing(t) && (any ? t->arm : t->id == selected)) {
      out[n++] = t->id;
    }
  }
  return n;
}

void daw_ui_midi_in_label(const DAW_TRACK *t, const DAW_UI_PORT *ports,
                          size_t n, char *buf, size_t cap) {
  char port[128];
  if (!t->midi_in) {
    snprintf(port, sizeof port, "All ins");
  } else if (!strcmp(t->midi_in, DAW_MIDI_IN_KEYS)) {
    snprintf(port, sizeof port, "Keyboard");
  } else if (!strcmp(t->midi_in, DAW_MIDI_IN_OFF)) {
    snprintf(buf, cap, "No input");
    return;
  } else {
    size_t i = 0;
    while (i < n && strcmp(ports[i].name, t->midi_in)) {
      i++;
    }
    const char *c = strchr(t->midi_in, ':');
    if (!t->midi_slot) {
      /* a slot each, in track order: a ninth port's has none */
      snprintf(port, sizeof port, "%s (past %d ports: unheard)",
               i < n       ? ports[i].desc
               : c && c[1] ? c + 1
                           : t->midi_in,
               DAW_UI_MIDI_IN_SLOTS);
    } else if (i < n) {
      snprintf(port, sizeof port, "%s", ports[i].desc);
    } else {
      snprintf(port, sizeof port, "%s (not here)",
               c && c[1] ? c + 1 : t->midi_in);
    }
  }
  if (t->midi_mpe == DAW_MPE_LOWER || t->midi_mpe == DAW_MPE_UPPER) {
    snprintf(buf, cap, "%s · MPE%s", port,
             t->midi_mpe == DAW_MPE_UPPER ? " upper" : "");
  } else if (t->midi_channel) {
    snprintf(buf, cap, "%s · %u", port, t->midi_channel);
  } else {
    snprintf(buf, cap, "%s", port);
  }
}

/* --- MPE's configuration (m7 e5a) ---------------------------------------- */

int daw_ui_mpe_seen(DAW_UI_MPE_SEEN *st, const DAW_MIDI_EVENT *ev,
                    uint8_t *zone, uint8_t *n) {
  if (ev->kind != DAW_MIDI_CC) {
    return DAW_UI_MPE_NONE;
  }
  const uint8_t port = ev->port <= DAW_MIDI_IN_SLOTS ? ev->port : 0;
  const uint8_t ch = ev->channel & 15;
  const uint8_t v = (uint8_t)(ev->value * 127.0f + 0.5f);
  switch (ev->data1) {
  case 101: /* the RPN's MSB, then its LSB */
    st->msb[port][ch] = v;
    st->on[port][ch] = 1;
    return DAW_UI_MPE_NONE;
  case 100:
    st->lsb[port][ch] = v;
    st->on[port][ch] = 1;
    return DAW_UI_MPE_NONE;
  case 6:
    break;
  default:
    return DAW_UI_MPE_NONE;
  }
  if (!st->on[port][ch] || st->msb[port][ch] != 0) {
    return DAW_UI_MPE_NONE;
  }
  if (st->lsb[port][ch] == 6 && (ch == 0 || ch == 15)) {
    *zone = ch == 0 ? DAW_MPE_LOWER : DAW_MPE_UPPER;
    *n = v > 15 ? 15 : v;
    return DAW_UI_MPE_ZONE;
  }
  if (st->lsb[port][ch] == 0 && ch != 0 && ch != 15) {
    *zone = DAW_MPE_OFF;
    *n = v;
    return DAW_UI_MPE_BEND;
  }
  return DAW_UI_MPE_NONE; /* a master's own range: the instrument's */
}

int daw_ui_mpe_apply(DAW_TRACK *t, int what, uint8_t zone, uint8_t n) {
  if (t->kind != DAW_TRACK_MIDI) {
    return 0;
  }
  if (what == DAW_UI_MPE_ZONE) {
    const uint8_t to =
        n ? zone : (t->midi_mpe == zone ? DAW_MPE_OFF : t->midi_mpe);
    if (to == t->midi_mpe) {
      return 0;
    }
    t->midi_mpe = to;
    return 1;
  }
  if (what == DAW_UI_MPE_BEND && t->midi_mpe != DAW_MPE_OFF && n >= 1 &&
      n <= 96) {
    const uint8_t b = n == DAW_MPE_BEND ? 0 : n;
    if (b == t->mpe_bend) {
      return 0;
    }
    t->mpe_bend = b;
    return 1;
  }
  return 0;
}
