/* Audio inputs on the screen (d4a): the sources kept up from the
 * driver, the patch sent to it from the tracks (ui/inputs.c), an audio
 * track's second header row -- arm, monitoring, its input --, and the
 * input picker. MIDI out's the same way (m4a): the hardware's ports, the
 * MIDI patch from the MIDI Outs, and the picker for a MIDI Out's port; the
 * MIDI outputs' list, the clock on or off per port (m4b), in its box; an
 * External Instrument's Audio From (m4c), the input picker's again, its
 * slots in the patch with the tracks' and its input's latency kept up. */

#include "screen_internal.h"

static const char *const MONITOR[] = {"Auto", "In", "Off"};

void daw_screen_sources(SCREEN *screen) {
  screen->n_srcs = screen->d ? daw_driver_sources(screen->d, screen->srcs,
                                                  DAW_DRIVER_SOURCES)
                             : 0;
  for (size_t i = 0; i < screen->n_srcs; i++) {
    screen->ui_srcs[i] =
        (DAW_UI_SOURCE){screen->srcs[i].name, screen->srcs[i].desc,
                        screen->srcs[i].channels, screen->srcs[i].is_default};
  }

  screen->n_ports = screen->d ? daw_driver_midi_ports(screen->d, screen->ports,
                                                      DAW_DRIVER_PORTS)
                              : 0;
  for (size_t i = 0; i < screen->n_ports; i++) {
    screen->ui_ports[i] =
        (DAW_UI_PORT){screen->ports[i].name, screen->ports[i].desc};
  }

  screen->n_msrcs =
      screen->d
          ? daw_driver_midi_sources(screen->d, screen->msrcs, DAW_DRIVER_PORTS)
          : 0;
  for (size_t i = 0; i < screen->n_msrcs; i++) {
    screen->ui_msrcs[i] =
        (DAW_UI_PORT){screen->msrcs[i].name, screen->msrcs[i].desc};
  }

  screen->srcs_ms = daw_screen_now_ms();
}

/* the External Instruments' input latencies (m4c) from the driver's,
 * by the slots the patch gave them (inside racks too); whether one moved */
static int in_latencies(DAW_CHAIN *chain, const DAW_DRIVER_INFO *info) {
  int moved = 0;
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      moved |= in_latencies(daw_rack_inner(device, k), info);
    }

    if (!device->type->takes_audio) {
      continue;
    }

    const uint32_t in_slot = device->in_slot[0];
    const uint32_t in_latency = info && in_slot && in_slot <= DAW_DRIVER_INPUTS
                                    ? info->in_latency[in_slot - 1]
                                    : 0;

    moved |= in_latency != device->in_latency;
    device->in_latency = in_latency;
  }

  return moved;
}

static int all_in_latencies(SCREEN *screen) {
  DAW_DRIVER_INFO info;
  if (screen->d) {
    daw_driver_info(screen->d, &info);
  }

  int moved = 0;
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    moved |=
        in_latencies(&screen->p->tracks[i]->chain, screen->d ? &info : NULL);
  }

  return moved | in_latencies(&screen->p->master, screen->d ? &info : NULL);
}

/* the tracks' slots from their inputs, and the driver's links to match
 * (sent only when they change); before every install */
void daw_screen_patch(SCREEN *screen) {
  DAW_UI_PATCH patches[DAW_UI_INPUT_SLOTS];
  size_t count = daw_ui_patch(screen->p, patches, DAW_UI_INPUT_SLOTS);
  DAW_DRIVER_PATCH patch[DAW_DRIVER_INPUTS];

  memset(patch, 0, sizeof patch);
  for (size_t k = 0; k < count && k < DAW_DRIVER_INPUTS; k++) {
    snprintf(patch[k].name, sizeof patch[k].name, "%s", patches[k].source);
    patch[k].channel = patches[k].channel;
  }

  if (screen->d && (count != screen->n_patch ||
                    memcmp(patch, screen->patch, sizeof patch))) {
    daw_driver_patch(screen->d, patch, count);
    memcpy(screen->patch, patch, sizeof patch);
    screen->n_patch = count;
  }

  const char *mp[DAW_UI_MIDI_SLOTS] = {0};
  all_in_latencies(screen); /* the slots just given (m4c) */
  uint32_t clock;
  size_t nm = daw_ui_midi_patch(screen->p, mp, DAW_UI_MIDI_SLOTS, &clock);

  /* the librarian's port (m5b) a slot too while its box is open */
  screen->sx.slot = 0xff;
  if (screen->sx.on && screen->sx.send && screen->sx.port[0]) {
    size_t idx = 0;
    while (idx < nm && strcmp(mp[idx], screen->sx.port)) {
      idx++;
    }

    if (idx == nm && nm < DAW_UI_MIDI_SLOTS) {
      mp[nm++] = screen->sx.port;
    }

    screen->sx.slot = idx < nm ? (uint8_t)idx : 0xff;
  }

  daw_engine_midi_clock(screen->e, clock);
  char names[DAW_DRIVER_MIDI_OUTS][96];

  memset(names, 0, sizeof names);
  for (size_t k = 0; k < nm && k < DAW_DRIVER_MIDI_OUTS; k++) {
    snprintf(names[k], sizeof names[k], "%s", mp[k]);
  }

  if (screen->d &&
      (nm != screen->n_mpatch || memcmp(names, screen->mpatch, sizeof names))) {
    const char *send[DAW_DRIVER_MIDI_OUTS];
    for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      send[k] = names[k];
    }

    daw_driver_midi_patch(screen->d, send, DAW_DRIVER_MIDI_OUTS);
    memcpy(screen->mpatch, names, sizeof names);
    screen->n_mpatch = nm;
  }

  /* MIDI in (m3): the MIDI tracks' ports a slot each */
  const char *ip[DAW_MIDI_IN_SLOTS] = {0};
  size_t in_count = daw_ui_midi_in_patch(screen->p, ip, DAW_MIDI_IN_SLOTS);

  if (screen->sx.on && !screen->sx.send && screen->sx.port[0]) {
    size_t idx = 0;
    while (idx < in_count && strcmp(ip[idx], screen->sx.port)) {
      idx++;
    }

    if (idx == in_count && in_count < DAW_MIDI_IN_SLOTS) {
      ip[in_count++] = screen->sx.port;
    }

    screen->sx.slot = idx < in_count ? (uint8_t)(idx + 1) : 0xff;
  }

  char in_names[DAW_MIDI_IN_SLOTS][96];
  memset(in_names, 0, sizeof in_names);

  for (size_t k = 0; k < in_count; k++) {
    snprintf(in_names[k], sizeof in_names[k], "%s", ip[k]);
  }

  if (screen->d && (in_count != screen->n_mipatch ||
                    memcmp(in_names, screen->mipatch, sizeof in_names))) {
    const char *send[DAW_MIDI_IN_SLOTS];
    for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
      send[k] = in_names[k];
    }

    daw_driver_midi_in_patch(screen->d, send, DAW_MIDI_IN_SLOTS);
    memcpy(screen->mipatch, in_names, sizeof in_names);
    screen->n_mipatch = in_count;
  }
}

/* what the hardware's held back by on top of the song's latency: the
 * graph's output latency, as the driver reports it now, less what the
 * driver holds MIDI back by itself -- and an
 * External Instrument's input latency moved: the song again (m4c) */
void daw_screen_midi_delay(SCREEN *screen) {
  if (!screen->d) {
    return;
  }

  DAW_DRIVER_INFO info;
  daw_driver_info(screen->d, &info);
  daw_engine_midi_delay(screen->e,
                        info.out_latency > info.midi_out_latency
                            ? info.out_latency - info.midi_out_latency
                            : 0);

  if (all_in_latencies(screen)) {
    daw_screen_reinstall(screen);
  }
}

/* any track armed with an input (a MIDI track's: All ins without one), or
 * monitoring it: the small quantum while it may be played */
int daw_screen_armed(const SCREEN *screen) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    const int input = track->kind == DAW_TRACK_MIDI ||
                      (track->kind == DAW_TRACK_AUDIO && track->input.source);

    if (input && (track->arm || track->monitor == DAW_MONITOR_IN)) {
      return 1;
    }
  }

  return 0;
}

/* whether a take would record MIDI track id (d4c, m3: ui/inputs.h's
 * daw_ui_midi_rec -- the armed MIDI tracks, or the selected one while
 * no track is: Ableton's auto-arm) */
int daw_screen_midi_rec(const SCREEN *screen, uint32_t id) {
  uint32_t ids[DAW_CAPTURE_MIDI];
  const size_t count =
      daw_ui_midi_rec(screen->p, screen->sel_id, ids, DAW_CAPTURE_MIDI);

  for (size_t i = 0; i < count; i++) {
    if (ids[i] == id) {
      return 1;
    }
  }

  return 0;
}

/* a track's second header row: ● (armed; a MIDI track recorded on
 * unarmed, Ableton's auto-arm, in the accent), its monitoring and its
 * input (an audio track's source, a MIDI track's port and channel) */
void daw_screen_input_row(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int x0, int w, const DAW_TRACK *track,
                          const CTUI_CELL *style) {
  const CTUI_CELL *off =
      style == &screen->sel ? style : &screen->dim; /* as M and S */
  if (track->kind == DAW_TRACK_MIDI) {
    daw_screen_toggle(screen, comp, row, x0, "●", track->arm,
                      track->arm                               ? &screen->warn
                      : daw_screen_midi_rec(screen, track->id) ? &screen->accent
                                                               : off);
    daw_screen_put(screen, comp, row, x0 + 2, MONITOR[track->monitor],
                   track->monitor == DAW_MONITOR_AUTO ? off : &screen->accent);
    char label[192];

    daw_ui_midi_in_label(track, screen->ui_msrcs, screen->n_msrcs, label,
                         sizeof label);
    daw_screen_put_cut(screen, comp, row, x0 + 7, label, w - 7,
                       track->midi_in || track->midi_channel ? style : off);
    return;
  }

  daw_screen_toggle(screen, comp, row, x0, "●", track->arm,
                    track->arm ? &screen->warn : off);
  daw_screen_put(screen, comp, row, x0 + 2, MONITOR[track->monitor],
                 track->monitor == DAW_MONITOR_AUTO ? off : &screen->accent);
  char label[192];

  daw_ui_input_label(&track->input, screen->ui_srcs, screen->n_srcs, label,
                     sizeof label);
  daw_screen_put_cut(screen, comp, row, x0 + 7, label, w - 7,
                     track->input.source ? style : off);
}

/* arm track i (Ableton's exclusive arm: the others disarmed, unless
 * several is asked for), or disarm it; an armed MIDI track takes the
 * notes whatever's selected */
void daw_screen_arm(SCREEN *screen, int i, int several) {
  DAW_TRACK *track = screen->p->tracks[i];
  if (track->kind == DAW_TRACK_GROUP || track->kind == DAW_TRACK_RETURN) {
    snprintf(screen->msg, sizeof screen->msg, "A %s has no input.",
             track->kind == DAW_TRACK_GROUP ? "group" : "return track");
    return;
  }

  if (!track->arm && daw_screen_frozen(screen, track)) {
    return; /* a frozen track takes no input (d9e) */
  }

  const int arm = !track->arm;
  for (size_t k = 0; arm && !several && k < screen->p->n_tracks; k++) {
    screen->p->tracks[k]->arm = 0;
  }

  track->arm = arm; /* saved with the project, not an undo step */
  daw_screen_route(screen);
  daw_screen_reinstall(screen);

  if (arm && track->kind == DAW_TRACK_AUDIO && !track->input.source) {
    snprintf(screen->msg, sizeof screen->msg,
             "%s armed, but it has no input: ctrl+shift+I picks one.",
             track->name);
  }
}

void daw_screen_monitor_next(SCREEN *screen, int i) {
  DAW_TRACK *track = screen->p->tracks[i];
  if (track->kind != DAW_TRACK_AUDIO && track->kind != DAW_TRACK_MIDI) {
    return;
  }

  char label[32];
  DAW_MONITOR next = (DAW_MONITOR)((track->monitor + 1) % 3);

  snprintf(label, sizeof label, "Monitor %s", MONITOR[next]);
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &track->monitor, sizeof track->monitor);
  track->monitor = next;
  daw_screen_done(screen);
  daw_screen_route(screen);
  daw_screen_reinstall(screen);
}

void daw_screen_reduced_toggle(SCREEN *screen) {
  screen->p->reduced_latency = !screen->p->reduced_latency;
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s",
           screen->p->reduced_latency
               ? "Reduced latency when monitoring: armed tracks (audio on "
                 "In too) heard early, not delayed to the others."
               : "Reduced latency when monitoring off: every track "
                 "delayed to the latest.");
}

/* a new audio track's input: the default source's (made inside the
 * edit that adds it) */
void daw_screen_input_default(SCREEN *screen, DAW_TRACK *track) {
  DAW_UI_INPUT_CHOICE choice;
  if (!screen->n_srcs) {
    daw_screen_sources(screen);
  }

  if (daw_ui_input_default(screen->ui_srcs, screen->n_srcs, &choice) &&
      daw_edit_name(screen->h, &track->input.source,
                    screen->srcs[choice.source].name)) {
    track->input.channel = choice.channel;
    track->input.channels = choice.channels;
  }
}

/* a MIDI track's input (m3), the picker's first lines: every port, the
 * computer keyboard, each hardware source, a port it names that isn't
 * here, no input -- the cursor on its own */
#define MIDI_ALL (-1)
#define MIDI_KEYS (-2)
#define MIDI_OFF (-3)
#define MIDI_GONE (-4)

static void midi_port_lines(SCREEN *screen, const DAW_TRACK *track) {
  const size_t max = sizeof screen->in_choices / sizeof screen->in_choices[0];
  screen->n_in_choices = 0;
  screen->in_sel = 0;
  screen->in_choices[screen->n_in_choices++] = (DAW_UI_INPUT_CHOICE){
      MIDI_ALL, 0, 0, "All ins (every port, the keyboard)"};
  screen->in_choices[screen->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){MIDI_KEYS, 0, 0, "Computer keyboard"};

  if (track->midi_in && !strcmp(track->midi_in, DAW_MIDI_IN_KEYS)) {
    screen->in_sel = 1;
  }

  int here = !track->midi_in || !strcmp(track->midi_in, DAW_MIDI_IN_KEYS) ||
             !strcmp(track->midi_in, DAW_MIDI_IN_OFF);
  for (size_t i = 0; i < screen->n_msrcs && screen->n_in_choices < max - 2;
       i++) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices];
    *choice = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(choice->label, sizeof choice->label, "%s", screen->msrcs[i].desc);

    if (track->midi_in && !strcmp(track->midi_in, screen->msrcs[i].name)) {
      screen->in_sel = (int)screen->n_in_choices;
      here = 1;
    }

    screen->n_in_choices++;
  }

  if (!here) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices];
    *choice = (DAW_UI_INPUT_CHOICE){MIDI_GONE, 0, 0, ""};
    const char *colon = strchr(track->midi_in, ':');

    snprintf(choice->label, sizeof choice->label, "%s (not here)",
             colon && colon[1] ? colon + 1 : track->midi_in);
    screen->in_sel = (int)screen->n_in_choices++;
  }

  screen->in_choices[screen->n_in_choices] =
      (DAW_UI_INPUT_CHOICE){MIDI_OFF, 0, 0, "No input"};
  if (track->midi_in && !strcmp(track->midi_in, DAW_MIDI_IN_OFF)) {
    screen->in_sel = (int)screen->n_in_choices;
  }

  screen->n_in_choices++;
}

/* ... then its channel's: every one, 1 to 16, then MPE's two zones (m7
 * e5a: `channels` the zone) */
static void midi_channel_lines(SCREEN *screen, const DAW_TRACK *track) {
  screen->n_in_choices = 0;
  for (uint32_t ch = 0; ch <= 16; ch++) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices++];
    *choice = (DAW_UI_INPUT_CHOICE){screen->in_midi_port, ch, 0, ""};

    if (ch) {
      snprintf(choice->label, sizeof choice->label, "Channel %u", ch);
    }

    else {
      snprintf(choice->label, sizeof choice->label, "All channels");
    }
  }

  screen->in_choices[screen->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){screen->in_midi_port, 0, DAW_MPE_LOWER,
                            "MPE, lower zone (master 1, notes on 2-16)"};
  screen->in_choices[screen->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){screen->in_midi_port, 0, DAW_MPE_UPPER,
                            "MPE, upper zone (master 16, notes on 15-1)"};
  screen->in_sel = track->midi_mpe == DAW_MPE_LOWER   ? 17
                   : track->midi_mpe == DAW_MPE_UPPER ? 18
                   : track->midi_channel <= 16        ? track->midi_channel
                                                      : 0;
}

/* ... and an MPE zone's: its notes' bend range (e5a; what a controller's
 * RPN 0 sets too), the track's selected */
static void midi_bend_lines(SCREEN *screen, const DAW_TRACK *track) {
  static const uint32_t RANGES[] = {2, 12, 24, DAW_MPE_BEND, 96};
  const uint32_t now = track->mpe_bend ? track->mpe_bend : DAW_MPE_BEND;

  screen->n_in_choices = 0;
  screen->in_sel = -1;

  for (size_t k = 0; k < sizeof RANGES / sizeof *RANGES; k++) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices];
    *choice = (DAW_UI_INPUT_CHOICE){screen->in_midi_port, RANGES[k],
                                    (uint32_t)screen->in_midi_zone, ""};
    snprintf(choice->label, sizeof choice->label, "Bend range %u semitones%s",
             RANGES[k], RANGES[k] == DAW_MPE_BEND ? " (MPE's default)" : "");

    if (RANGES[k] == now) {
      screen->in_sel = (int)screen->n_in_choices;
    }

    screen->n_in_choices++;
  }

  if (screen->in_sel < 0) {
    /* another, from a controller or the file */
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices];
    *choice = (DAW_UI_INPUT_CHOICE){screen->in_midi_port, now,
                                    (uint32_t)screen->in_midi_zone, ""};
    snprintf(choice->label, sizeof choice->label,
             "Bend range %u semitones (as set)", now);
    screen->in_sel = (int)screen->n_in_choices++;
  }
}

void daw_screen_open_inputs(SCREEN *screen, int i) {
  DAW_TRACK *track = screen->p->tracks[i];
  if (track->kind == DAW_TRACK_MIDI) {
    daw_screen_sources(screen);
    midi_port_lines(screen, track);
    screen->in_track = i;
    screen->in_device = 0;
    screen->in_clock = screen->in_audio = 0;
    screen->in_midi = 1;
    screen->in_picking = 1;

    return;
  }

  if (track->kind != DAW_TRACK_AUDIO) {
    snprintf(screen->msg, sizeof screen->msg,
             "Only an audio or a MIDI track has an input.");
    return;
  }

  daw_screen_sources(screen);
  screen->n_in_choices = daw_ui_input_choices(
      screen->ui_srcs, screen->n_srcs, screen->in_choices,
      sizeof screen->in_choices / sizeof screen->in_choices[0]);
  screen->in_sel = (int)daw_ui_input_find(
      screen->in_choices, screen->n_in_choices, screen->ui_srcs, &track->input);
  screen->in_track = i;
  screen->in_device = 0;
  screen->in_clock = screen->in_audio = screen->in_midi = 0;
  screen->in_picking = 1;
}

/* an External Instrument's source: the input picker's lines (No input,
 * the pairs, the channels), at its own */
void daw_screen_open_audio_from(SCREEN *screen, const DAW_DEVICE *device) {
  daw_screen_sources(screen);
  screen->n_in_choices = daw_ui_input_choices(
      screen->ui_srcs, screen->n_srcs, screen->in_choices,
      sizeof screen->in_choices / sizeof screen->in_choices[0]);
  screen->in_sel =
      (int)daw_ui_input_find(screen->in_choices, screen->n_in_choices,
                             screen->ui_srcs, &device->audio_in);
  screen->in_device = device->id;
  screen->in_track = -1;
  screen->in_clock = screen->in_midi = 0;
  screen->in_audio = 1;
  screen->in_picking = 1;
}

/* a MIDI Out's port picked: "No port", then the hardware's ports */
void daw_screen_open_ports(SCREEN *screen, const DAW_DEVICE *device) {
  daw_screen_sources(screen);
  const size_t max = sizeof screen->in_choices / sizeof screen->in_choices[0];

  screen->n_in_choices = 0;
  screen->in_sel = 0;
  screen->in_choices[screen->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){-1, 0, 0, "No port"};

  for (size_t i = 0; i < screen->n_ports && screen->n_in_choices < max; i++) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices];
    *choice = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(choice->label, sizeof choice->label, "%s", screen->ports[i].desc);

    if (device->port && !strcmp(device->port, screen->ports[i].name)) {
      screen->in_sel = (int)screen->n_in_choices;
    }

    screen->n_in_choices++;
  }

  screen->in_device = device->id;
  screen->in_track = -1;
  screen->in_clock = screen->in_audio = screen->in_midi = 0;
  screen->in_picking = 1;
}

/* the clock's lines: the hardware's ports (source: its index), then the
 * ports it goes to that aren't here now (source -1, channel: its index
 * in the project's) -- so they can be turned off */
static void clock_lines(SCREEN *screen) {
  const size_t max = sizeof screen->in_choices / sizeof screen->in_choices[0];
  screen->n_in_choices = 0;

  for (size_t i = 0; i < screen->n_ports && screen->n_in_choices < max; i++) {
    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices++];
    *choice = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(choice->label, sizeof choice->label, "%s %s",
             daw_project_clock(screen->p, screen->ports[i].name) ? "● clock"
                                                                 : "○ off  ",
             screen->ports[i].desc);
  }

  for (size_t k = 0; k < screen->p->n_clock_ports && screen->n_in_choices < max;
       k++) {
    const char *name = screen->p->clock_ports[k];
    size_t i = 0;

    while (i < screen->n_ports && strcmp(screen->ports[i].name, name)) {
      i++;
    }

    if (i < screen->n_ports) {
      continue;
    }

    DAW_UI_INPUT_CHOICE *choice = &screen->in_choices[screen->n_in_choices++];
    *choice = (DAW_UI_INPUT_CHOICE){-1, (uint32_t)k, 0, ""};
    const char *colon = strchr(name, ':');

    snprintf(choice->label, sizeof choice->label, "● clock %s (not here)",
             colon && colon[1] ? colon + 1 : name);
  }

  if (screen->in_sel >= (int)screen->n_in_choices) {
    screen->in_sel = screen->n_in_choices ? (int)screen->n_in_choices - 1 : 0;
  }
}

void daw_screen_open_clock(SCREEN *screen) {
  daw_screen_sources(screen);
  screen->in_sel = 0;
  clock_lines(screen);
  screen->in_device = 0;
  screen->in_track = -1;
  screen->in_clock = 1;
  screen->in_audio = screen->in_midi = 0;
  screen->in_picking = 1;
}

/* the clock turned on or off at the line's port: saved, not an undo step;
 * the patch sent again (the box stays) */
static void clock_toggle(SCREEN *screen, const DAW_UI_INPUT_CHOICE *choice) {
  const char *name =
      choice->source >= 0 && (size_t)choice->source < screen->n_ports
          ? screen->ports[choice->source].name
      : choice->source < 0 && choice->channel < screen->p->n_clock_ports
          ? screen->p->clock_ports[choice->channel]
          : NULL;
  if (!name) {
    return;
  }

  char label[160];
  snprintf(label, sizeof label, "%s",
           choice->source >= 0 ? screen->ports[choice->source].desc
                               : choice->label);
  const int on = !daw_project_clock(screen->p, name);

  if (!daw_project_set_clock(screen->p, name, on)) {
    daw_screen_fail(screen, "Out of memory.");
    return;
  }

  daw_screen_patch(screen);
  clock_lines(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s: %s", label,
           on ? "the clock goes there (start, stop, song position)"
              : "no clock");
}

/* the port picked onto its MIDI Out: saved, not an undo step (an input's
 * way) */
static void set_port(SCREEN *screen, const DAW_UI_INPUT_CHOICE *choice) {
  DAW_DEVICE *device = daw_project_device(screen->p, screen->in_device);
  if (!device) {
    return;
  }

  const char *name =
      choice->source >= 0 && (size_t)choice->source < screen->n_ports
          ? screen->ports[choice->source].name
          : NULL;
  if (!daw_device_set_port(device, name)) {
    daw_screen_fail(screen, "Out of memory.");
    return;
  }

  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s: %s", device->type->name,
           name ? choice->label : "no port (sends nowhere)");
}

/* the source picked onto its External Instrument: saved, not an undo
 * step (its port's way) */
static void set_audio(SCREEN *screen, const DAW_UI_INPUT_CHOICE *choice) {
  DAW_DEVICE *device = daw_project_device(screen->p, screen->in_device);
  if (!device) {
    return;
  }

  const int none =
      choice->source < 0 || (size_t)choice->source >= screen->n_srcs;
  if (!daw_device_set_audio(device,
                            none ? NULL : screen->srcs[choice->source].name,
                            choice->channel, choice->channels)) {
    daw_screen_fail(screen, "Out of memory.");
    return;
  }

  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg, "%s: %s", device->type->name,
           none ? "no input (hears nothing back)" : choice->label);
}

/* a MIDI track's port picked: its channel next (the box stays) -- or,
 * no input, that at once; the channel picked: both onto the track, an
 * undo step (an audio track's input's way) */
static void set_midi_in(SCREEN *screen, const DAW_UI_INPUT_CHOICE *choice) {
  if (screen->in_track < 0 || screen->in_track >= (int)screen->p->n_tracks) {
    return;
  }

  DAW_TRACK *track = screen->p->tracks[screen->in_track];
  if (screen->in_midi == 1 && choice->source != MIDI_OFF) {
    screen->in_midi_port = choice->source;
    screen->in_midi = 2;
    midi_channel_lines(screen, track);
    screen->in_picking = 1;

    return;
  }

  if (screen->in_midi == 2 && choice->channels) {
    screen->in_midi_zone =
        (int)choice->channels; /* a zone: its bend range next */
    screen->in_midi = 3;
    midi_bend_lines(screen, track);
    screen->in_picking = 1;

    return;
  }

  const char *name =
      choice->source == MIDI_OFF    ? DAW_MIDI_IN_OFF
      : choice->source == MIDI_KEYS ? DAW_MIDI_IN_KEYS
      : choice->source == MIDI_GONE ? track->midi_in
      : choice->source >= 0 && (size_t)choice->source < screen->n_msrcs
          ? screen->msrcs[choice->source].name
          : NULL;
  char keep[96] = "";

  if (name == track->midi_in && name) {
    snprintf(keep, sizeof keep, "%s", name); /* edit_name frees it */
    name = keep;
  }

  daw_screen_edit(screen, "Change the MIDI input");
  daw_edit_touch(screen->h, &track->midi_channel, sizeof track->midi_channel);
  daw_edit_touch(screen->h, &track->midi_mpe, sizeof track->midi_mpe);
  daw_edit_touch(screen->h, &track->mpe_bend, sizeof track->mpe_bend);
  daw_edit_name(screen->h, &track->midi_in, name);
  const int zone = screen->in_midi == 3 && choice->source != MIDI_OFF;

  track->midi_channel =
      choice->source == MIDI_OFF || zone ? 0 : (uint8_t)choice->channel;
  track->midi_mpe = zone ? (uint8_t)choice->channels : DAW_MPE_OFF;

  if (zone) {
    track->mpe_bend =
        choice->channel == DAW_MPE_BEND ? 0 : (uint8_t)choice->channel;
  }

  daw_screen_done(screen);
  screen->in_midi = 0;
  daw_screen_route(screen);
  daw_screen_reinstall(screen);

  if (track->midi_in && !track->midi_slot &&
      strcmp(track->midi_in, DAW_MIDI_IN_KEYS) &&
      strcmp(track->midi_in, DAW_MIDI_IN_OFF)) {
    snprintf(screen->msg, sizeof screen->msg,
             "%.200s: the project's tracks already listen to %d ports, the "
             "most there are -- this one's unheard.",
             track->name, DAW_UI_MIDI_IN_SLOTS);
  }
}

static void set_input(SCREEN *screen, const DAW_UI_INPUT_CHOICE *choice) {
  if (screen->in_midi) {
    set_midi_in(screen, choice);
    return;
  }

  if (screen->in_clock) {
    clock_toggle(screen, choice);
    return;
  }

  if (screen->in_audio) {
    set_audio(screen, choice);
    return;
  }

  if (screen->in_device) {
    set_port(screen, choice);
    return;
  }

  if (screen->in_track < 0 || screen->in_track >= (int)screen->p->n_tracks) {
    return;
  }

  DAW_TRACK *track = screen->p->tracks[screen->in_track];
  daw_screen_edit(screen, "Change the input");
  daw_edit_touch(screen->h, &track->input.channel, sizeof track->input.channel);
  daw_edit_touch(screen->h, &track->input.channels,
                 sizeof track->input.channels);

  if (choice->source < 0) {
    daw_edit_name(screen->h, &track->input.source, NULL);
  }

  else if (daw_edit_name(screen->h, &track->input.source,
                         screen->srcs[choice->source].name)) {
    track->input.channel = choice->channel;
    track->input.channels = choice->channels;
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

/* the picker's box in a window rows x cols: its corner, size, the lines
 * it shows and the first of them */
typedef struct {
  int y0, x0, w, h, shown, top;
} BOX;

static BOX box(const SCREEN *screen, int rows, int cols) {
  const int n_in_choices = (int)screen->n_in_choices;
  BOX box = {0, 0, 48, n_in_choices + 4, 0, 0};

  box.w = box.w > cols ? cols : box.w;
  box.h = box.h > rows ? rows : box.h;
  box.y0 = (rows - box.h) / 2;
  box.x0 = (cols - box.w) / 2;
  box.shown = box.h - 4 > 0 ? box.h - 4 : 0;
  box.top = screen->in_sel - box.shown / 2;
  box.top =
      box.top > n_in_choices - box.shown ? n_in_choices - box.shown : box.top;
  box.top = box.top < 0 ? 0 : box.top;

  return box;
}

/* the picker: a box of the choices around the cursor's, lit */
void daw_screen_inputs_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols) {
  const int n_in_choices = (int)screen->n_in_choices;
  const BOX the_box = box(screen, rows, cols);
  const int w = the_box.w;
  const int h = the_box.h;
  const int y0 = the_box.y0;
  const int x0 = the_box.x0;
  const int y1 = y0 + h - 1;
  const int shown = the_box.shown;
  const int top = the_box.top;

  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(screen, comp, y, x0, w, " ", &screen->text);
  }

  daw_screen_fill(screen, comp, y0, x0 + 1, w - 2, "─", &screen->accent);
  daw_screen_fill(screen, comp, y1, x0 + 1, w - 2, "─", &screen->accent);

  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(screen, comp, y, x0, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x0 + w - 1, "│", &screen->accent);
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + w - 1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x0 + w - 1, "┘", &screen->accent);
  char title[160];
  const DAW_DEVICE *device =
      screen->in_device ? daw_project_device(screen->p, screen->in_device)
                        : NULL;
  const char *tname =
      screen->in_track >= 0 && screen->in_track < (int)screen->p->n_tracks
          ? screen->p->tracks[screen->in_track]->name
          : "";

  if (screen->in_midi) {
    snprintf(title, sizeof title, " MIDI FROM: %.100s%s ", tname,
             screen->in_midi == 2   ? " · CHANNEL"
             : screen->in_midi == 3 ? " · MPE BEND RANGE"
                                    : "");
  }

  else if (screen->in_clock) {
    snprintf(title, sizeof title, " MIDI OUTPUTS: CLOCK ");
  }

  else if (device && screen->in_audio) {
    snprintf(title, sizeof title, " AUDIO FROM: %s ", device->type->name);
  }

  else if (device) {
    snprintf(title, sizeof title, " MIDI TO: %s ", device->type->name);
  }

  else {
    snprintf(title, sizeof title, " AUDIO FROM: %s ", tname);
  }

  daw_screen_put_cut(screen, comp, y0, x0 + 2, title, w - 4, &screen->accent);
  for (int k = 0; k < shown && top + k < n_in_choices; k++) {
    const int i = top + k;
    const CTUI_CELL *style = i == screen->in_sel ? &screen->sel : &screen->text;

    daw_screen_fill(screen, comp, y0 + 1 + k, x0 + 1, w - 2, " ", style);
    daw_screen_put_cut(screen, comp, y0 + 1 + k, x0 + 2,
                       screen->in_choices[i].label, w - 4, style);
  }

  const int midi = (screen->in_device && !screen->in_audio) || screen->in_clock;
  daw_screen_put_cut(
      screen, comp, y1 - 1, x0 + 2,
      screen->in_clock && n_in_choices ? "Enter clock on / off  Esc close"
      : screen->in_midi || (midi ? screen->n_ports : screen->n_srcs)
          ? "Enter pick  Esc close"
      : midi ? "No MIDI ports: plug one in.  Esc close"
             : "No sources: plug one in.  Esc close",
      w - 4, &screen->dim);
}

void daw_screen_inputs_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int n_in_choices = (int)screen->n_in_choices;
  if (keypress->type == CTUI_KEY_ESC) {
    screen->in_picking = 0;
    return;
  }

  if (n_in_choices == 0) {
    return;
  }

  if (screen->in_clock &&
      (keypress->type == CTUI_KEY_ENTER ||
       (keypress->type == CTUI_KEY_CHAR && keypress->ch == ' '))) {
    clock_toggle(screen,
                 &screen->in_choices[screen->in_sel]); /* the box stays */
    return;
  }

  switch (keypress->type) {
  case CTUI_KEY_UP:
    screen->in_sel = (screen->in_sel + n_in_choices - 1) % n_in_choices;
    return;
  case CTUI_KEY_DOWN:
    screen->in_sel = (screen->in_sel + 1) % n_in_choices;
    return;
  case CTUI_KEY_PGUP:
    screen->in_sel = screen->in_sel > 8 ? screen->in_sel - 8 : 0;
    return;
  case CTUI_KEY_PGDN:
    screen->in_sel = screen->in_sel + 8 < n_in_choices ? screen->in_sel + 8
                                                       : n_in_choices - 1;
    return;
  case CTUI_KEY_ENTER:
    screen->in_picking = 0;
    set_input(screen, &screen->in_choices[screen->in_sel]);
    return;
  default:
    return;
  }
}

/* the wheel moves the cursor, a click picks a line, one outside closes
 * it; nothing reaches under it */
void daw_screen_inputs_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row, int col, int rows, int cols) {
  const int n_in_choices = (int)screen->n_in_choices;
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int step = mouse->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1;
    screen->in_sel =
        screen->in_sel + step < 0
            ? 0
            : (screen->in_sel + step >= n_in_choices ? n_in_choices - 1
                                                     : screen->in_sel + step);
    return;
  }

  if (mouse->action != CTUI_MOUSE_PRESS) {
    return;
  }

  const BOX the_box = box(screen, rows, cols);
  const int line = row - the_box.y0 - 1;

  if (col <= the_box.x0 || col >= the_box.x0 + the_box.w - 1 || line < 0 ||
      line >= the_box.shown || the_box.top + line >= n_in_choices) {
    screen->in_picking = 0;
    return;
  }

  screen->in_sel = the_box.top + line;
  screen->in_picking = screen->in_clock; /* the clock's list stays open */
  set_input(screen, &screen->in_choices[screen->in_sel]);
}
