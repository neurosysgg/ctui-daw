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

void daw_screen_sources(SCREEN *s) {
  s->n_srcs = s->d ? daw_driver_sources(s->d, s->srcs, DAW_DRIVER_SOURCES) : 0;
  for (size_t i = 0; i < s->n_srcs; i++) {
    s->ui_srcs[i] = (DAW_UI_SOURCE){s->srcs[i].name, s->srcs[i].desc,
                                    s->srcs[i].channels, s->srcs[i].is_default};
  }
  s->n_ports =
      s->d ? daw_driver_midi_ports(s->d, s->ports, DAW_DRIVER_PORTS) : 0;
  for (size_t i = 0; i < s->n_ports; i++) {
    s->ui_ports[i] = (DAW_UI_PORT){s->ports[i].name, s->ports[i].desc};
  }
  s->n_msrcs =
      s->d ? daw_driver_midi_sources(s->d, s->msrcs, DAW_DRIVER_PORTS) : 0;
  for (size_t i = 0; i < s->n_msrcs; i++) {
    s->ui_msrcs[i] = (DAW_UI_PORT){s->msrcs[i].name, s->msrcs[i].desc};
  }
  s->srcs_ms = daw_screen_now_ms();
}

/* the External Instruments' input latencies (m4c) from the driver's,
 * by the slots the patch gave them (inside racks too); whether one moved */
static int in_latencies(DAW_CHAIN *c, const DAW_DRIVER_INFO *info) {
  int moved = 0;
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      moved |= in_latencies(daw_rack_inner(d, k), info);
    }
    if (!d->type->takes_audio) {
      continue;
    }
    const uint32_t k = d->in_slot[0];
    const uint32_t l =
        info && k && k <= DAW_DRIVER_INPUTS ? info->in_latency[k - 1] : 0;
    moved |= l != d->in_latency;
    d->in_latency = l;
  }
  return moved;
}

static int all_in_latencies(SCREEN *s) {
  DAW_DRIVER_INFO info;
  if (s->d) {
    daw_driver_info(s->d, &info);
  }
  int moved = 0;
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    moved |= in_latencies(&s->p->tracks[i]->chain, s->d ? &info : NULL);
  }
  return moved | in_latencies(&s->p->master, s->d ? &info : NULL);
}

/* the tracks' slots from their inputs, and the driver's links to match
 * (sent only when they change); before every install */
void daw_screen_patch(SCREEN *s) {
  DAW_UI_PATCH up[DAW_UI_INPUT_SLOTS];
  size_t n = daw_ui_patch(s->p, up, DAW_UI_INPUT_SLOTS);
  DAW_DRIVER_PATCH dp[DAW_DRIVER_INPUTS];
  memset(dp, 0, sizeof dp);
  for (size_t k = 0; k < n && k < DAW_DRIVER_INPUTS; k++) {
    snprintf(dp[k].name, sizeof dp[k].name, "%s", up[k].source);
    dp[k].channel = up[k].channel;
  }
  if (s->d && (n != s->n_patch || memcmp(dp, s->patch, sizeof dp))) {
    daw_driver_patch(s->d, dp, n);
    memcpy(s->patch, dp, sizeof dp);
    s->n_patch = n;
  }
  const char *mp[DAW_UI_MIDI_SLOTS] = {0};
  all_in_latencies(s); /* the slots just given (m4c) */
  uint32_t clock;
  size_t nm = daw_ui_midi_patch(s->p, mp, DAW_UI_MIDI_SLOTS, &clock);
  /* the librarian's port (m5b) a slot too while its box is open */
  s->sx.slot = 0xff;
  if (s->sx.on && s->sx.send && s->sx.port[0]) {
    size_t k = 0;
    while (k < nm && strcmp(mp[k], s->sx.port)) {
      k++;
    }
    if (k == nm && nm < DAW_UI_MIDI_SLOTS) {
      mp[nm++] = s->sx.port;
    }
    s->sx.slot = k < nm ? (uint8_t)k : 0xff;
  }
  daw_engine_midi_clock(s->e, clock);
  char names[DAW_DRIVER_MIDI_OUTS][96];
  memset(names, 0, sizeof names);
  for (size_t k = 0; k < nm && k < DAW_DRIVER_MIDI_OUTS; k++) {
    snprintf(names[k], sizeof names[k], "%s", mp[k]);
  }
  if (s->d && (nm != s->n_mpatch || memcmp(names, s->mpatch, sizeof names))) {
    const char *send[DAW_DRIVER_MIDI_OUTS];
    for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      send[k] = names[k];
    }
    daw_driver_midi_patch(s->d, send, DAW_DRIVER_MIDI_OUTS);
    memcpy(s->mpatch, names, sizeof names);
    s->n_mpatch = nm;
  }
  /* MIDI in (m3): the MIDI tracks' ports a slot each */
  const char *ip[DAW_MIDI_IN_SLOTS] = {0};
  size_t ni = daw_ui_midi_in_patch(s->p, ip, DAW_MIDI_IN_SLOTS);
  if (s->sx.on && !s->sx.send && s->sx.port[0]) {
    size_t k = 0;
    while (k < ni && strcmp(ip[k], s->sx.port)) {
      k++;
    }
    if (k == ni && ni < DAW_MIDI_IN_SLOTS) {
      ip[ni++] = s->sx.port;
    }
    s->sx.slot = k < ni ? (uint8_t)(k + 1) : 0xff;
  }
  char in_names[DAW_MIDI_IN_SLOTS][96];
  memset(in_names, 0, sizeof in_names);
  for (size_t k = 0; k < ni; k++) {
    snprintf(in_names[k], sizeof in_names[k], "%s", ip[k]);
  }
  if (s->d &&
      (ni != s->n_mipatch || memcmp(in_names, s->mipatch, sizeof in_names))) {
    const char *send[DAW_MIDI_IN_SLOTS];
    for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
      send[k] = in_names[k];
    }
    daw_driver_midi_in_patch(s->d, send, DAW_MIDI_IN_SLOTS);
    memcpy(s->mipatch, in_names, sizeof in_names);
    s->n_mipatch = ni;
  }
}

/* what the hardware's held back by on top of the song's latency: the
 * graph's output latency, as the driver reports it now, less what the
 * driver holds MIDI back by itself -- and an
 * External Instrument's input latency moved: the song again (m4c) */
void daw_screen_midi_delay(SCREEN *s) {
  if (!s->d) {
    return;
  }
  DAW_DRIVER_INFO info;
  daw_driver_info(s->d, &info);
  daw_engine_midi_delay(s->e, info.out_latency > info.midi_out_latency
                                  ? info.out_latency - info.midi_out_latency
                                  : 0);
  if (all_in_latencies(s)) {
    daw_screen_reinstall(s);
  }
}

/* any track armed with an input (a MIDI track's: All ins without one), or
 * monitoring it: the small quantum while it may be played */
int daw_screen_armed(const SCREEN *s) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    const int input = t->kind == DAW_TRACK_MIDI ||
                      (t->kind == DAW_TRACK_AUDIO && t->input.source);
    if (input && (t->arm || t->monitor == DAW_MONITOR_IN)) {
      return 1;
    }
  }
  return 0;
}

/* whether a take would record MIDI track id (d4c, m3: ui/inputs.h's
 * daw_ui_midi_rec -- the armed MIDI tracks, or the selected one while
 * no track is: Ableton's auto-arm) */
int daw_screen_midi_rec(const SCREEN *s, uint32_t id) {
  uint32_t ids[DAW_CAPTURE_MIDI];
  const size_t n = daw_ui_midi_rec(s->p, s->sel_id, ids, DAW_CAPTURE_MIDI);
  for (size_t i = 0; i < n; i++) {
    if (ids[i] == id) {
      return 1;
    }
  }
  return 0;
}

/* a track's second header row: ● (armed; a MIDI track recorded on
 * unarmed, Ableton's auto-arm, in the accent), its monitoring and its
 * input (an audio track's source, a MIDI track's port and channel) */
void daw_screen_input_row(SCREEN *s, CTUI_COMPOSITOR *c, int row, int x0, int w,
                          const DAW_TRACK *t, const CTUI_CELL *st) {
  const CTUI_CELL *off = st == &s->sel ? st : &s->dim; /* as M and S */
  if (t->kind == DAW_TRACK_MIDI) {
    daw_screen_toggle(s, c, row, x0, "●", t->arm,
                      t->arm                          ? &s->warn
                      : daw_screen_midi_rec(s, t->id) ? &s->accent
                                                      : off);
    daw_screen_put(s, c, row, x0 + 2, MONITOR[t->monitor],
                   t->monitor == DAW_MONITOR_AUTO ? off : &s->accent);
    char label[192];
    daw_ui_midi_in_label(t, s->ui_msrcs, s->n_msrcs, label, sizeof label);
    daw_screen_put_cut(s, c, row, x0 + 7, label, w - 7,
                       t->midi_in || t->midi_channel ? st : off);
    return;
  }
  daw_screen_toggle(s, c, row, x0, "●", t->arm, t->arm ? &s->warn : off);
  daw_screen_put(s, c, row, x0 + 2, MONITOR[t->monitor],
                 t->monitor == DAW_MONITOR_AUTO ? off : &s->accent);
  char label[192];
  daw_ui_input_label(&t->input, s->ui_srcs, s->n_srcs, label, sizeof label);
  daw_screen_put_cut(s, c, row, x0 + 7, label, w - 7,
                     t->input.source ? st : off);
}

/* arm track i (Ableton's exclusive arm: the others disarmed, unless
 * several is asked for), or disarm it; an armed MIDI track takes the
 * notes whatever's selected */
void daw_screen_arm(SCREEN *s, int i, int several) {
  DAW_TRACK *t = s->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP || t->kind == DAW_TRACK_RETURN) {
    snprintf(s->msg, sizeof s->msg, "A %s has no input.",
             t->kind == DAW_TRACK_GROUP ? "group" : "return track");
    return;
  }
  if (!t->arm && daw_screen_frozen(s, t)) {
    return; /* a frozen track takes no input (d9e) */
  }
  const int arm = !t->arm;
  for (size_t k = 0; arm && !several && k < s->p->n_tracks; k++) {
    s->p->tracks[k]->arm = 0;
  }
  t->arm = arm; /* saved with the project, not an undo step */
  daw_screen_route(s);
  daw_screen_reinstall(s);
  if (arm && t->kind == DAW_TRACK_AUDIO && !t->input.source) {
    snprintf(s->msg, sizeof s->msg,
             "%s armed, but it has no input: ctrl+shift+I picks one.", t->name);
  }
}

void daw_screen_monitor_next(SCREEN *s, int i) {
  DAW_TRACK *t = s->p->tracks[i];
  if (t->kind != DAW_TRACK_AUDIO && t->kind != DAW_TRACK_MIDI) {
    return;
  }
  char label[32];
  DAW_MONITOR next = (DAW_MONITOR)((t->monitor + 1) % 3);
  snprintf(label, sizeof label, "Monitor %s", MONITOR[next]);
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &t->monitor, sizeof t->monitor);
  t->monitor = next;
  daw_screen_done(s);
  daw_screen_route(s);
  daw_screen_reinstall(s);
}

void daw_screen_reduced_toggle(SCREEN *s) {
  s->p->reduced_latency = !s->p->reduced_latency;
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s",
           s->p->reduced_latency
               ? "Reduced latency when monitoring: armed tracks (audio on "
                 "In too) heard early, not delayed to the others."
               : "Reduced latency when monitoring off: every track "
                 "delayed to the latest.");
}

/* a new audio track's input: the default source's (made inside the
 * edit that adds it) */
void daw_screen_input_default(SCREEN *s, DAW_TRACK *t) {
  DAW_UI_INPUT_CHOICE d;
  if (!s->n_srcs) {
    daw_screen_sources(s);
  }
  if (daw_ui_input_default(s->ui_srcs, s->n_srcs, &d) &&
      daw_edit_name(s->h, &t->input.source, s->srcs[d.source].name)) {
    t->input.channel = d.channel;
    t->input.channels = d.channels;
  }
}

/* a MIDI track's input (m3), the picker's first lines: every port, the
 * computer keyboard, each hardware source, a port it names that isn't
 * here, no input -- the cursor on its own */
#define MIDI_ALL (-1)
#define MIDI_KEYS (-2)
#define MIDI_OFF (-3)
#define MIDI_GONE (-4)

static void midi_port_lines(SCREEN *s, const DAW_TRACK *t) {
  const size_t max = sizeof s->in_choices / sizeof s->in_choices[0];
  s->n_in_choices = 0;
  s->in_sel = 0;
  s->in_choices[s->n_in_choices++] = (DAW_UI_INPUT_CHOICE){
      MIDI_ALL, 0, 0, "All ins (every port, the keyboard)"};
  s->in_choices[s->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){MIDI_KEYS, 0, 0, "Computer keyboard"};
  if (t->midi_in && !strcmp(t->midi_in, DAW_MIDI_IN_KEYS)) {
    s->in_sel = 1;
  }
  int here = !t->midi_in || !strcmp(t->midi_in, DAW_MIDI_IN_KEYS) ||
             !strcmp(t->midi_in, DAW_MIDI_IN_OFF);
  for (size_t i = 0; i < s->n_msrcs && s->n_in_choices < max - 2; i++) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices];
    *c = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(c->label, sizeof c->label, "%s", s->msrcs[i].desc);
    if (t->midi_in && !strcmp(t->midi_in, s->msrcs[i].name)) {
      s->in_sel = (int)s->n_in_choices;
      here = 1;
    }
    s->n_in_choices++;
  }
  if (!here) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices];
    *c = (DAW_UI_INPUT_CHOICE){MIDI_GONE, 0, 0, ""};
    const char *dev = strchr(t->midi_in, ':');
    snprintf(c->label, sizeof c->label, "%s (not here)",
             dev && dev[1] ? dev + 1 : t->midi_in);
    s->in_sel = (int)s->n_in_choices++;
  }
  s->in_choices[s->n_in_choices] =
      (DAW_UI_INPUT_CHOICE){MIDI_OFF, 0, 0, "No input"};
  if (t->midi_in && !strcmp(t->midi_in, DAW_MIDI_IN_OFF)) {
    s->in_sel = (int)s->n_in_choices;
  }
  s->n_in_choices++;
}

/* ... then its channel's: every one, 1 to 16, then MPE's two zones (m7
 * e5a: `channels` the zone) */
static void midi_channel_lines(SCREEN *s, const DAW_TRACK *t) {
  s->n_in_choices = 0;
  for (uint32_t ch = 0; ch <= 16; ch++) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices++];
    *c = (DAW_UI_INPUT_CHOICE){s->in_midi_port, ch, 0, ""};
    if (ch) {
      snprintf(c->label, sizeof c->label, "Channel %u", ch);
    } else {
      snprintf(c->label, sizeof c->label, "All channels");
    }
  }
  s->in_choices[s->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){s->in_midi_port, 0, DAW_MPE_LOWER,
                            "MPE, lower zone (master 1, notes on 2-16)"};
  s->in_choices[s->n_in_choices++] =
      (DAW_UI_INPUT_CHOICE){s->in_midi_port, 0, DAW_MPE_UPPER,
                            "MPE, upper zone (master 16, notes on 15-1)"};
  s->in_sel = t->midi_mpe == DAW_MPE_LOWER   ? 17
              : t->midi_mpe == DAW_MPE_UPPER ? 18
              : t->midi_channel <= 16        ? t->midi_channel
                                             : 0;
}

/* ... and an MPE zone's: its notes' bend range (e5a; what a controller's
 * RPN 0 sets too), the track's selected */
static void midi_bend_lines(SCREEN *s, const DAW_TRACK *t) {
  static const uint32_t RANGES[] = {2, 12, 24, DAW_MPE_BEND, 96};
  const uint32_t now = t->mpe_bend ? t->mpe_bend : DAW_MPE_BEND;
  s->n_in_choices = 0;
  s->in_sel = -1;
  for (size_t k = 0; k < sizeof RANGES / sizeof *RANGES; k++) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices];
    *c = (DAW_UI_INPUT_CHOICE){s->in_midi_port, RANGES[k],
                               (uint32_t)s->in_midi_zone, ""};
    snprintf(c->label, sizeof c->label, "Bend range %u semitones%s", RANGES[k],
             RANGES[k] == DAW_MPE_BEND ? " (MPE's default)" : "");
    if (RANGES[k] == now) {
      s->in_sel = (int)s->n_in_choices;
    }
    s->n_in_choices++;
  }
  if (s->in_sel < 0) { /* another, from a controller or the file */
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices];
    *c = (DAW_UI_INPUT_CHOICE){s->in_midi_port, now, (uint32_t)s->in_midi_zone,
                               ""};
    snprintf(c->label, sizeof c->label, "Bend range %u semitones (as set)",
             now);
    s->in_sel = (int)s->n_in_choices++;
  }
}

void daw_screen_open_inputs(SCREEN *s, int i) {
  DAW_TRACK *t = s->p->tracks[i];
  if (t->kind == DAW_TRACK_MIDI) {
    daw_screen_sources(s);
    midi_port_lines(s, t);
    s->in_track = i;
    s->in_device = 0;
    s->in_clock = s->in_audio = 0;
    s->in_midi = 1;
    s->in_picking = 1;
    return;
  }
  if (t->kind != DAW_TRACK_AUDIO) {
    snprintf(s->msg, sizeof s->msg,
             "Only an audio or a MIDI track has an input.");
    return;
  }
  daw_screen_sources(s);
  s->n_in_choices =
      daw_ui_input_choices(s->ui_srcs, s->n_srcs, s->in_choices,
                           sizeof s->in_choices / sizeof s->in_choices[0]);
  s->in_sel = (int)daw_ui_input_find(s->in_choices, s->n_in_choices, s->ui_srcs,
                                     &t->input);
  s->in_track = i;
  s->in_device = 0;
  s->in_clock = s->in_audio = s->in_midi = 0;
  s->in_picking = 1;
}

/* an External Instrument's source: the input picker's lines (No input,
 * the pairs, the channels), at its own */
void daw_screen_open_audio_from(SCREEN *s, const DAW_DEVICE *d) {
  daw_screen_sources(s);
  s->n_in_choices =
      daw_ui_input_choices(s->ui_srcs, s->n_srcs, s->in_choices,
                           sizeof s->in_choices / sizeof s->in_choices[0]);
  s->in_sel = (int)daw_ui_input_find(s->in_choices, s->n_in_choices, s->ui_srcs,
                                     &d->audio_in);
  s->in_device = d->id;
  s->in_track = -1;
  s->in_clock = s->in_midi = 0;
  s->in_audio = 1;
  s->in_picking = 1;
}

/* a MIDI Out's port picked: "No port", then the hardware's ports */
void daw_screen_open_ports(SCREEN *s, const DAW_DEVICE *d) {
  daw_screen_sources(s);
  const size_t max = sizeof s->in_choices / sizeof s->in_choices[0];
  s->n_in_choices = 0;
  s->in_sel = 0;
  s->in_choices[s->n_in_choices++] = (DAW_UI_INPUT_CHOICE){-1, 0, 0, "No port"};
  for (size_t i = 0; i < s->n_ports && s->n_in_choices < max; i++) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices];
    *c = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(c->label, sizeof c->label, "%s", s->ports[i].desc);
    if (d->port && !strcmp(d->port, s->ports[i].name)) {
      s->in_sel = (int)s->n_in_choices;
    }
    s->n_in_choices++;
  }
  s->in_device = d->id;
  s->in_track = -1;
  s->in_clock = s->in_audio = s->in_midi = 0;
  s->in_picking = 1;
}

/* the clock's lines: the hardware's ports (source: its index), then the
 * ports it goes to that aren't here now (source -1, channel: its index
 * in the project's) -- so they can be turned off */
static void clock_lines(SCREEN *s) {
  const size_t max = sizeof s->in_choices / sizeof s->in_choices[0];
  s->n_in_choices = 0;
  for (size_t i = 0; i < s->n_ports && s->n_in_choices < max; i++) {
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices++];
    *c = (DAW_UI_INPUT_CHOICE){(int)i, 0, 0, ""};
    snprintf(c->label, sizeof c->label, "%s %s",
             daw_project_clock(s->p, s->ports[i].name) ? "● clock" : "○ off  ",
             s->ports[i].desc);
  }
  for (size_t k = 0; k < s->p->n_clock_ports && s->n_in_choices < max; k++) {
    const char *name = s->p->clock_ports[k];
    size_t i = 0;
    while (i < s->n_ports && strcmp(s->ports[i].name, name)) {
      i++;
    }
    if (i < s->n_ports) {
      continue;
    }
    DAW_UI_INPUT_CHOICE *c = &s->in_choices[s->n_in_choices++];
    *c = (DAW_UI_INPUT_CHOICE){-1, (uint32_t)k, 0, ""};
    const char *dev = strchr(name, ':');
    snprintf(c->label, sizeof c->label, "● clock %s (not here)",
             dev && dev[1] ? dev + 1 : name);
  }
  if (s->in_sel >= (int)s->n_in_choices) {
    s->in_sel = s->n_in_choices ? (int)s->n_in_choices - 1 : 0;
  }
}

void daw_screen_open_clock(SCREEN *s) {
  daw_screen_sources(s);
  s->in_sel = 0;
  clock_lines(s);
  s->in_device = 0;
  s->in_track = -1;
  s->in_clock = 1;
  s->in_audio = s->in_midi = 0;
  s->in_picking = 1;
}

/* the clock turned on or off at the line's port: saved, not an undo step;
 * the patch sent again (the box stays) */
static void clock_toggle(SCREEN *s, const DAW_UI_INPUT_CHOICE *ch) {
  const char *name = ch->source >= 0 && (size_t)ch->source < s->n_ports
                         ? s->ports[ch->source].name
                     : ch->source < 0 && ch->channel < s->p->n_clock_ports
                         ? s->p->clock_ports[ch->channel]
                         : NULL;
  if (!name) {
    return;
  }
  char label[160];
  snprintf(label, sizeof label, "%s",
           ch->source >= 0 ? s->ports[ch->source].desc : ch->label);
  const int on = !daw_project_clock(s->p, name);
  if (!daw_project_set_clock(s->p, name, on)) {
    daw_screen_fail(s, "Out of memory.");
    return;
  }
  daw_screen_patch(s);
  clock_lines(s);
  snprintf(s->msg, sizeof s->msg, "%s: %s", label,
           on ? "the clock goes there (start, stop, song position)"
              : "no clock");
}

/* the port picked onto its MIDI Out: saved, not an undo step (an input's
 * way) */
static void set_port(SCREEN *s, const DAW_UI_INPUT_CHOICE *ch) {
  DAW_DEVICE *d = daw_project_device(s->p, s->in_device);
  if (!d) {
    return;
  }
  const char *name = ch->source >= 0 && (size_t)ch->source < s->n_ports
                         ? s->ports[ch->source].name
                         : NULL;
  if (!daw_device_set_port(d, name)) {
    daw_screen_fail(s, "Out of memory.");
    return;
  }
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s: %s", d->type->name,
           name ? ch->label : "no port (sends nowhere)");
}

/* the source picked onto its External Instrument: saved, not an undo
 * step (its port's way) */
static void set_audio(SCREEN *s, const DAW_UI_INPUT_CHOICE *ch) {
  DAW_DEVICE *d = daw_project_device(s->p, s->in_device);
  if (!d) {
    return;
  }
  const int none = ch->source < 0 || (size_t)ch->source >= s->n_srcs;
  if (!daw_device_set_audio(d, none ? NULL : s->srcs[ch->source].name,
                            ch->channel, ch->channels)) {
    daw_screen_fail(s, "Out of memory.");
    return;
  }
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%s: %s", d->type->name,
           none ? "no input (hears nothing back)" : ch->label);
}

/* a MIDI track's port picked: its channel next (the box stays) -- or,
 * no input, that at once; the channel picked: both onto the track, an
 * undo step (an audio track's input's way) */
static void set_midi_in(SCREEN *s, const DAW_UI_INPUT_CHOICE *ch) {
  if (s->in_track < 0 || s->in_track >= (int)s->p->n_tracks) {
    return;
  }
  DAW_TRACK *t = s->p->tracks[s->in_track];
  if (s->in_midi == 1 && ch->source != MIDI_OFF) {
    s->in_midi_port = ch->source;
    s->in_midi = 2;
    midi_channel_lines(s, t);
    s->in_picking = 1;
    return;
  }
  if (s->in_midi == 2 && ch->channels) {
    s->in_midi_zone = (int)ch->channels; /* a zone: its bend range next */
    s->in_midi = 3;
    midi_bend_lines(s, t);
    s->in_picking = 1;
    return;
  }
  const char *name = ch->source == MIDI_OFF    ? DAW_MIDI_IN_OFF
                     : ch->source == MIDI_KEYS ? DAW_MIDI_IN_KEYS
                     : ch->source == MIDI_GONE ? t->midi_in
                     : ch->source >= 0 && (size_t)ch->source < s->n_msrcs
                         ? s->msrcs[ch->source].name
                         : NULL;
  char keep[96] = "";
  if (name == t->midi_in && name) {
    snprintf(keep, sizeof keep, "%s", name); /* edit_name frees it */
    name = keep;
  }
  daw_screen_edit(s, "Change the MIDI input");
  daw_edit_touch(s->h, &t->midi_channel, sizeof t->midi_channel);
  daw_edit_touch(s->h, &t->midi_mpe, sizeof t->midi_mpe);
  daw_edit_touch(s->h, &t->mpe_bend, sizeof t->mpe_bend);
  daw_edit_name(s->h, &t->midi_in, name);
  const int zone = s->in_midi == 3 && ch->source != MIDI_OFF;
  t->midi_channel = ch->source == MIDI_OFF || zone ? 0 : (uint8_t)ch->channel;
  t->midi_mpe = zone ? (uint8_t)ch->channels : DAW_MPE_OFF;
  if (zone) {
    t->mpe_bend = ch->channel == DAW_MPE_BEND ? 0 : (uint8_t)ch->channel;
  }
  daw_screen_done(s);
  s->in_midi = 0;
  daw_screen_route(s);
  daw_screen_reinstall(s);
  if (t->midi_in && !t->midi_slot && strcmp(t->midi_in, DAW_MIDI_IN_KEYS) &&
      strcmp(t->midi_in, DAW_MIDI_IN_OFF)) {
    snprintf(s->msg, sizeof s->msg,
             "%.200s: the project's tracks already listen to %d ports, the "
             "most there are -- this one's unheard.",
             t->name, DAW_UI_MIDI_IN_SLOTS);
  }
}

static void set_input(SCREEN *s, const DAW_UI_INPUT_CHOICE *ch) {
  if (s->in_midi) {
    set_midi_in(s, ch);
    return;
  }
  if (s->in_clock) {
    clock_toggle(s, ch);
    return;
  }
  if (s->in_audio) {
    set_audio(s, ch);
    return;
  }
  if (s->in_device) {
    set_port(s, ch);
    return;
  }
  if (s->in_track < 0 || s->in_track >= (int)s->p->n_tracks) {
    return;
  }
  DAW_TRACK *t = s->p->tracks[s->in_track];
  daw_screen_edit(s, "Change the input");
  daw_edit_touch(s->h, &t->input.channel, sizeof t->input.channel);
  daw_edit_touch(s->h, &t->input.channels, sizeof t->input.channels);
  if (ch->source < 0) {
    daw_edit_name(s->h, &t->input.source, NULL);
  } else if (daw_edit_name(s->h, &t->input.source, s->srcs[ch->source].name)) {
    t->input.channel = ch->channel;
    t->input.channels = ch->channels;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

/* the picker's box in a window rows x cols: its corner, size, the lines
 * it shows and the first of them */
typedef struct {
  int y0, x0, w, h, shown, top;
} BOX;

static BOX box(const SCREEN *s, int rows, int cols) {
  const int n = (int)s->n_in_choices;
  BOX b = {0, 0, 48, n + 4, 0, 0};
  b.w = b.w > cols ? cols : b.w;
  b.h = b.h > rows ? rows : b.h;
  b.y0 = (rows - b.h) / 2;
  b.x0 = (cols - b.w) / 2;
  b.shown = b.h - 4 > 0 ? b.h - 4 : 0;
  b.top = s->in_sel - b.shown / 2;
  b.top = b.top > n - b.shown ? n - b.shown : b.top;
  b.top = b.top < 0 ? 0 : b.top;
  return b;
}

/* the picker: a box of the choices around the cursor's, lit */
void daw_screen_inputs_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  const int n = (int)s->n_in_choices;
  const BOX b = box(s, rows, cols);
  const int w = b.w, h = b.h, y0 = b.y0, x0 = b.x0, y1 = y0 + h - 1;
  const int shown = b.shown, top = b.top;
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  char title[160];
  const DAW_DEVICE *dev =
      s->in_device ? daw_project_device(s->p, s->in_device) : NULL;
  const char *tname = s->in_track >= 0 && s->in_track < (int)s->p->n_tracks
                          ? s->p->tracks[s->in_track]->name
                          : "";
  if (s->in_midi) {
    snprintf(title, sizeof title, " MIDI FROM: %.100s%s ", tname,
             s->in_midi == 2   ? " · CHANNEL"
             : s->in_midi == 3 ? " · MPE BEND RANGE"
                               : "");
  } else if (s->in_clock) {
    snprintf(title, sizeof title, " MIDI OUTPUTS: CLOCK ");
  } else if (dev && s->in_audio) {
    snprintf(title, sizeof title, " AUDIO FROM: %s ", dev->type->name);
  } else if (dev) {
    snprintf(title, sizeof title, " MIDI TO: %s ", dev->type->name);
  } else {
    snprintf(title, sizeof title, " AUDIO FROM: %s ", tname);
  }
  daw_screen_put_cut(s, c, y0, x0 + 2, title, w - 4, &s->accent);
  for (int k = 0; k < shown && top + k < n; k++) {
    const int i = top + k;
    const CTUI_CELL *st = i == s->in_sel ? &s->sel : &s->text;
    daw_screen_fill(s, c, y0 + 1 + k, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y0 + 1 + k, x0 + 2, s->in_choices[i].label, w - 4,
                       st);
  }
  const int midi = (s->in_device && !s->in_audio) || s->in_clock;
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->in_clock && n ? "Enter clock on / off  Esc close"
                     : s->in_midi || (midi ? s->n_ports : s->n_srcs)
                         ? "Enter pick  Esc close"
                     : midi ? "No MIDI ports: plug one in.  Esc close"
                            : "No sources: plug one in.  Esc close",
                     w - 4, &s->dim);
}

void daw_screen_inputs_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int n = (int)s->n_in_choices;
  if (k->type == CTUI_KEY_ESC) {
    s->in_picking = 0;
    return;
  }
  if (n == 0) {
    return;
  }
  if (s->in_clock && (k->type == CTUI_KEY_ENTER ||
                      (k->type == CTUI_KEY_CHAR && k->ch == ' '))) {
    clock_toggle(s, &s->in_choices[s->in_sel]); /* the box stays */
    return;
  }
  switch (k->type) {
  case CTUI_KEY_UP:
    s->in_sel = (s->in_sel + n - 1) % n;
    return;
  case CTUI_KEY_DOWN:
    s->in_sel = (s->in_sel + 1) % n;
    return;
  case CTUI_KEY_PGUP:
    s->in_sel = s->in_sel > 8 ? s->in_sel - 8 : 0;
    return;
  case CTUI_KEY_PGDN:
    s->in_sel = s->in_sel + 8 < n ? s->in_sel + 8 : n - 1;
    return;
  case CTUI_KEY_ENTER:
    s->in_picking = 0;
    set_input(s, &s->in_choices[s->in_sel]);
    return;
  default:
    return;
  }
}

/* the wheel moves the cursor, a click picks a line, one outside closes
 * it; nothing reaches under it */
void daw_screen_inputs_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                             int col, int rows, int cols) {
  const int n = (int)s->n_in_choices;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int d = m->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1;
    s->in_sel =
        s->in_sel + d < 0 ? 0 : (s->in_sel + d >= n ? n - 1 : s->in_sel + d);
    return;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return;
  }
  const BOX b = box(s, rows, cols);
  const int line = r - b.y0 - 1;
  if (col <= b.x0 || col >= b.x0 + b.w - 1 || line < 0 || line >= b.shown ||
      b.top + line >= n) {
    s->in_picking = 0;
    return;
  }
  s->in_sel = b.top + line;
  s->in_picking = s->in_clock; /* the clock's list stays open */
  set_input(s, &s->in_choices[s->in_sel]);
}
