#include "inputs.h"

#include <stdio.h>
#include <string.h>

/* `input`'s channels a slot each (a channel already taken shares its slot):
 * 1 + each slot into slot[] (0 past them) */
static void patch_input(const DAW_INPUT *input, DAW_UI_PATCH *out, size_t *len,
                        size_t max, uint32_t slot[2]) {
  slot[0] = slot[1] = 0;
  const uint32_t chans = input->channels == 1 ? 1 : 2;

  for (uint32_t c = 0; input->source && c < chans; c++) {
    const uint32_t ch = input->channel + c;
    size_t idx = 0;

    while (idx < *len &&
           (out[idx].channel != ch || strcmp(out[idx].source, input->source))) {
      idx++;
    }

    if (idx == *len && *len < max) {
      out[(*len)++] = (DAW_UI_PATCH){input->source, ch};
    }

    slot[c] = idx < *len ? (uint32_t)idx + 1 : 0;
  }

  if (!slot[0]) {
    slot[1] = 0;
  }
}

static void patch_chain(DAW_CHAIN *chain, DAW_UI_PATCH *out, size_t *len,
                        size_t max) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      patch_chain(daw_rack_inner(device, k), out, len, max);
    }

    device->in_slot[0] = device->in_slot[1] = 0;
    if (device->type->takes_audio) {
      patch_input(&device->audio_in, out, len, max, device->in_slot);
    }
  }
}

size_t daw_ui_patch(DAW_PROJECT *project, DAW_UI_PATCH *out, size_t max) {
  size_t count = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_TRACK *track = project->tracks[i];
    track->slot[0] = track->slot[1] = -1;

    if (track->kind != DAW_TRACK_AUDIO || !track->input.source) {
      continue;
    }

    const uint32_t chans = track->input.channels == 1 ? 1 : 2;
    for (uint32_t c = 0; c < chans; c++) {
      const uint32_t ch = track->input.channel + c;
      size_t idx = 0;

      while (idx < count && (out[idx].channel != ch ||
                             strcmp(out[idx].source, track->input.source))) {
        idx++;
      }

      if (idx == count && count < max) {
        out[count++] = (DAW_UI_PATCH){track->input.source, ch};
      }

      track->slot[c] = idx < count ? (int)idx : -1;
    }

    if (track->slot[0] < 0) {
      track->slot[1] = -1;
    }
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    patch_chain(&project->tracks[i]->chain, out, &count, max);
  }

  patch_chain(&project->master, out, &count, max);
  return count;
}

static void midi_chain(DAW_CHAIN *chain, const char **out, size_t *len,
                       size_t max) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      midi_chain(daw_rack_inner(device, k), out, len, max);
    }

    device->out_slot = 0;
    if (!device->type->sends_midi || !device->port) {
      continue;
    }

    size_t idx = 0;
    while (idx < *len && strcmp(out[idx], device->port)) {
      idx++;
    }

    if (idx == *len && *len < max) {
      out[(*len)++] = device->port;
    }

    device->out_slot = idx < *len ? (uint32_t)idx + 1 : 0;
  }
}

size_t daw_ui_midi_patch(DAW_PROJECT *project, const char **out, size_t max,
                         uint32_t *clock) {
  size_t count = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    midi_chain(&project->tracks[i]->chain, out, &count, max);
  }

  midi_chain(&project->master, out, &count, max);
  *clock = 0;

  for (size_t c = 0; c < project->n_clock_ports; c++) {
    size_t idx = 0;
    while (idx < count && strcmp(out[idx], project->clock_ports[c])) {
      idx++;
    }

    if (idx == count && count < max) {
      out[count++] = project->clock_ports[c];
    }

    *clock |= idx < count && idx < 32 ? 1u << idx : 0;
  }

  return count;
}

void daw_ui_port_label(const DAW_DEVICE *device, const DAW_UI_PORT *ports,
                       size_t count, char *buf, size_t cap) {
  if (!device->port) {
    snprintf(buf, cap, "No port");
    return;
  }

  for (size_t i = 0; i < count; i++) {
    if (!strcmp(ports[i].name, device->port)) {
      snprintf(buf, cap, "%s", ports[i].desc);
      return;
    }
  }

  /* "TD-3:TD-3 MIDI 1": past the device's name, as the driver shows it */
  const char *colon = strchr(device->port, ':');
  snprintf(buf, cap, "%s (not here)",
           colon && colon[1] ? colon + 1 : device->port);
}

void daw_ui_input_channels(const DAW_INPUT *input, char *buf, size_t cap) {
  if (!input->source) {
    snprintf(buf, cap, "%s", "");
  }

  else if (input->channels == 1) {
    snprintf(buf, cap, "%u", input->channel + 1);
  }

  else {
    snprintf(buf, cap, "%u/%u", input->channel + 1, input->channel + 2);
  }
}

static const DAW_UI_SOURCE *source_of(const DAW_UI_SOURCE *source, size_t count,
                                      const char *name) {
  for (size_t i = 0; name && i < count; i++) {
    if (strcmp(source[i].name, name) == 0) {
      return &source[i];
    }
  }

  return NULL;
}

void daw_ui_input_label(const DAW_INPUT *input, const DAW_UI_SOURCE *source,
                        size_t count, char *buf, size_t cap) {
  if (!input->source) {
    snprintf(buf, cap, "%s", "No input");
    return;
  }

  char ch[24];
  daw_ui_input_channels(input, ch, sizeof ch);
  const DAW_UI_SOURCE *other_source = source_of(source, count, input->source);

  snprintf(buf, cap, "%s %s", ch,
           other_source ? other_source->desc : "(not here)");
}

static void choice(DAW_UI_INPUT_CHOICE *out, size_t *idx, size_t max,
                   int source, uint32_t channel, uint32_t channels,
                   const char *desc) {
  if (*idx >= max) {
    return;
  }

  DAW_UI_INPUT_CHOICE *choice = &out[(*idx)++];
  choice->source = source;
  choice->channel = channel;
  choice->channels = channels;

  if (source < 0) {
    snprintf(choice->label, sizeof choice->label, "%s", "No input");
  }

  else if (channels == 1) {
    snprintf(choice->label, sizeof choice->label, "%s: %u", desc, channel + 1);
  }

  else {
    snprintf(choice->label, sizeof choice->label, "%s: %u/%u", desc,
             channel + 1, channel + 2);
  }
}

size_t daw_ui_input_choices(const DAW_UI_SOURCE *source, size_t count,
                            DAW_UI_INPUT_CHOICE *out, size_t max) {
  size_t idx = 0;
  choice(out, &idx, max, -1, 0, 0, NULL);

  for (size_t i = 0; i < count; i++) {
    for (uint32_t c = 0; c + 1 < source[i].channels; c += 2) {
      choice(out, &idx, max, (int)i, c, 2, source[i].desc);
    }

    for (uint32_t c = 0; c < source[i].channels; c++) {
      choice(out, &idx, max, (int)i, c, 1, source[i].desc);
    }
  }

  return idx;
}

size_t daw_ui_input_find(const DAW_UI_INPUT_CHOICE *choice, size_t count,
                         const DAW_UI_SOURCE *source, const DAW_INPUT *input) {
  for (size_t k = 1; input->source && k < count; k++) {
    const uint32_t chans = input->channels == 1 ? 1 : 2;
    if (strcmp(source[choice[k].source].name, input->source) == 0 &&
        choice[k].channel == input->channel && choice[k].channels == chans) {
      return k;
    }
  }

  return 0;
}

int daw_ui_input_default(const DAW_UI_SOURCE *source, size_t count,
                         DAW_UI_INPUT_CHOICE *out) {
  size_t at = 0;
  while (at < count && !source[at].is_default) {
    at++;
  }

  at = at < count ? at : 0;
  if (count == 0 || source[at].channels == 0) {
    return 0;
  }

  size_t idx = 0;
  choice(out, &idx, 1, (int)at, 0, source[at].channels > 1 ? 2 : 1,
         source[at].desc);
  return 1;
}

/* --- MIDI in (m3) ------------------------------------------------------- */

/* `track`'s port is a port's (not every port, the keyboard or none) */
static int names_port(const DAW_TRACK *track) {
  return track->midi_in && strcmp(track->midi_in, DAW_MIDI_IN_KEYS) &&
         strcmp(track->midi_in, DAW_MIDI_IN_OFF);
}

size_t daw_ui_midi_in_patch(DAW_PROJECT *project, const char **out,
                            size_t max) {
  size_t count = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    DAW_TRACK *track = project->tracks[i];
    track->midi_slot = 0;

    if (track->kind != DAW_TRACK_MIDI || !names_port(track)) {
      continue;
    }

    size_t idx = 0;
    while (idx < count && strcmp(out[idx], track->midi_in)) {
      idx++;
    }

    if (idx == count && count < max) {
      out[count++] = track->midi_in;
    }

    track->midi_slot = idx < count ? (uint8_t)(idx + 1) : 0;
  }

  return count;
}

static int hears_nothing(const DAW_TRACK *track) {
  return track->kind != DAW_TRACK_MIDI || track->frozen ||
         (track->midi_in && !strcmp(track->midi_in, DAW_MIDI_IN_OFF));
}

size_t daw_ui_midi_listen(const DAW_PROJECT *project, uint32_t selected,
                          DAW_ENGINE_LISTENER *out, size_t max) {
  int armed = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    armed |=
        project->tracks[i]->kind == DAW_TRACK_MIDI && project->tracks[i]->arm;
  }

  size_t count = 0;
  for (size_t i = 0; i < project->n_tracks && count < max; i++) {
    const DAW_TRACK *track = project->tracks[i];
    const int as_armed = track->arm || (!armed && track->id == selected);

    if (hears_nothing(track) ||
        !(as_armed || track->monitor == DAW_MONITOR_IN)) {
      continue;
    }

    out[count++] = (DAW_ENGINE_LISTENER){
        track->id,
        !track->midi_in    ? DAW_MIDI_PORT_ANY
        : track->midi_slot ? track->midi_slot
                           : DAW_MIDI_PORT_NONE,
        track->midi_channel <= 16 ? track->midi_channel : 0,
        track->monitor != DAW_MONITOR_OFF,
        track->midi_mpe <= DAW_MPE_UPPER ? track->midi_mpe : 0,
        track->mpe_bend};
  }

  return count;
}

int daw_ui_hears_keys(const DAW_PROJECT *project,
                      const DAW_ENGINE_LISTENER *listener) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (track->id == listener->track_id) {
      return !track->midi_in || !strcmp(track->midi_in, DAW_MIDI_IN_KEYS);
    }
  }

  return 0;
}

size_t daw_ui_midi_rec(const DAW_PROJECT *project, uint32_t selected,
                       uint32_t *out, size_t max) {
  int any = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    any |= project->tracks[i]->arm;
  }

  size_t count = 0;
  for (size_t i = 0; i < project->n_tracks && count < max; i++) {
    const DAW_TRACK *track = project->tracks[i];
    if (!hears_nothing(track) && (any ? track->arm : track->id == selected)) {
      out[count++] = track->id;
    }
  }

  return count;
}

void daw_ui_midi_in_label(const DAW_TRACK *track, const DAW_UI_PORT *ports,
                          size_t count, char *buf, size_t cap) {
  char port[128];
  if (!track->midi_in) {
    snprintf(port, sizeof port, "All ins");
  }

  else if (!strcmp(track->midi_in, DAW_MIDI_IN_KEYS)) {
    snprintf(port, sizeof port, "Keyboard");
  }

  else if (!strcmp(track->midi_in, DAW_MIDI_IN_OFF)) {
    snprintf(buf, cap, "No input");
    return;
  }

  else {
    size_t i = 0;
    while (i < count && strcmp(ports[i].name, track->midi_in)) {
      i++;
    }

    const char *colon = strchr(track->midi_in, ':');
    if (!track->midi_slot) {
      /* a slot each, in track order: a ninth port's has none */
      snprintf(port, sizeof port, "%s (past %d ports: unheard)",
               i < count           ? ports[i].desc
               : colon && colon[1] ? colon + 1
                                   : track->midi_in,
               DAW_UI_MIDI_IN_SLOTS);
    }

    else if (i < count) {
      snprintf(port, sizeof port, "%s", ports[i].desc);
    }

    else {
      snprintf(port, sizeof port, "%s (not here)",
               colon && colon[1] ? colon + 1 : track->midi_in);
    }
  }

  if (track->midi_mpe == DAW_MPE_LOWER || track->midi_mpe == DAW_MPE_UPPER) {
    snprintf(buf, cap, "%s · MPE%s", port,
             track->midi_mpe == DAW_MPE_UPPER ? " upper" : "");
  }

  else if (track->midi_channel) {
    snprintf(buf, cap, "%s · %u", port, track->midi_channel);
  }

  else {
    snprintf(buf, cap, "%s", port);
  }
}

/* --- MPE's configuration (m7 e5a) ---------------------------------------- */

int daw_ui_mpe_seen(DAW_UI_MPE_SEEN *st, const DAW_MIDI_EVENT *event,
                    uint8_t *zone, uint8_t *n) {
  if (event->kind != DAW_MIDI_CC) {
    return DAW_UI_MPE_NONE;
  }

  const uint8_t port = event->port <= DAW_MIDI_IN_SLOTS ? event->port : 0;
  const uint8_t ch = event->channel & 15;
  const uint8_t value = (uint8_t)(event->value * 127.0f + 0.5f);

  switch (event->data1) {
  case 101: /* the RPN's MSB, then its LSB */
    st->msb[port][ch] = value;
    st->on[port][ch] = 1;
    return DAW_UI_MPE_NONE;
  case 100:
    st->lsb[port][ch] = value;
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
    *n = value > 15 ? 15 : value;
    return DAW_UI_MPE_ZONE;
  }

  if (st->lsb[port][ch] == 0 && ch != 0 && ch != 15) {
    *zone = DAW_MPE_OFF;
    *n = value;
    return DAW_UI_MPE_BEND;
  }

  return DAW_UI_MPE_NONE; /* a master's own range: the instrument's */
}

int daw_ui_mpe_apply(DAW_TRACK *track, int what, uint8_t zone, uint8_t count) {
  if (track->kind != DAW_TRACK_MIDI) {
    return 0;
  }

  if (what == DAW_UI_MPE_ZONE) {
    const uint8_t to =
        count ? zone
              : (track->midi_mpe == zone ? DAW_MPE_OFF : track->midi_mpe);
    if (to == track->midi_mpe) {
      return 0;
    }

    track->midi_mpe = to;
    return 1;
  }

  if (what == DAW_UI_MPE_BEND && track->midi_mpe != DAW_MPE_OFF && count >= 1 &&
      count <= 96) {
    const uint8_t b = count == DAW_MPE_BEND ? 0 : count;
    if (b == track->mpe_bend) {
      return 0;
    }

    track->mpe_bend = b;
    return 1;
  }

  return 0;
}
