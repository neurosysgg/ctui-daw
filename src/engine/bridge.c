#include "bridge.h"

#include <stdatomic.h>
#include <string.h>

#include "stream.h"

size_t daw_bridge_shm_size(uint32_t max_block) {
  size_t head = (sizeof(DAW_BRIDGE_SHM) + 63) & ~(size_t)63;
  return head + (size_t)2 * DAW_MAX_BUSES * DAW_BRIDGE_CHANNELS * max_block *
                    sizeof(float);
}

/* channel at, max_block floats a channel */
static float *audio(DAW_BRIDGE_SHM *shm, uint32_t at, uint32_t max_block) {
  size_t head = (sizeof(DAW_BRIDGE_SHM) + 63) & ~(size_t)63;
  return (float *)((char *)shm + head) + (size_t)at * max_block;
}

float *daw_bridge_in(DAW_BRIDGE_SHM *shm, uint32_t bus, uint32_t ch) {
  return audio(shm, bus * DAW_BRIDGE_CHANNELS + ch, shm->max_block);
}

float *daw_bridge_out(DAW_BRIDGE_SHM *shm, uint32_t bus, uint32_t ch) {
  return audio(shm, (DAW_MAX_BUSES + bus) * DAW_BRIDGE_CHANNELS + ch,
               shm->max_block);
}

void daw_bridge_take_buses(DAW_BRIDGE *bridge) {
  const DAW_BRIDGE_SHM *shm = bridge->shm;
  bridge->n_in = shm->n_in < DAW_MAX_BUSES ? shm->n_in : DAW_MAX_BUSES;
  bridge->n_out = shm->n_out < DAW_MAX_BUSES ? shm->n_out : DAW_MAX_BUSES;

  for (uint32_t k = 0; k < DAW_MAX_BUSES; k++) {
    const uint32_t in = shm->in_ch[k];
    const uint32_t out = shm->out_ch[k];

    bridge->in_ch[k] = in < DAW_BRIDGE_CHANNELS ? in : DAW_BRIDGE_CHANNELS;
    bridge->out_ch[k] = out < DAW_BRIDGE_CHANNELS ? out : DAW_BRIDGE_CHANNELS;
  }
}

/* a channel's audio by `bridge`'s own stride (daw_bridge_in / out read the
 * block's) */
static float *in_of(const DAW_BRIDGE *bridge, uint32_t bus, uint32_t ch) {
  return audio(bridge->shm, bus * DAW_BRIDGE_CHANNELS + ch, bridge->max_block);
}

static float *out_of(const DAW_BRIDGE *bridge, uint32_t bus, uint32_t ch) {
  return in_of(bridge, DAW_MAX_BUSES + bus, ch);
}

/* an instance: its bridge (the host's), and what the plugin was last
 * sent of the notes */
typedef struct {
  DAW_BRIDGE *b;
  const DAW_HOST *host;
  const DAW_BRIDGE_PLUGIN *plugin;
  DAW_ROLE role;
  uint32_t seq;
  int waiting;       /* a block went late: its answer comes first */
  int keep;          /* the plugin's own values stand: set_param ignored */
  int settled;       /* offline_settle has run */
  uint8_t held[128]; /* the notes on, as the DAW plays them */
  uint8_t sent[128]; /* as the plugin was told */
  uint8_t out[128];  /* m8b: a MIDI effect's, as passed on by it */
} DEV;

size_t daw_bridge_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(DEV);
}

DAW_BRIDGE *daw_bridge_of(void *state) { return ((DEV *)state)->b; }

void daw_bridge_init(void *state, const DAW_SETUP *setup, const void *data) {
  DEV *dev = state;
  dev->host = setup->host;
  dev->plugin = setup->type ? setup->type->plugin : NULL;
  dev->role = setup->type ? setup->type->role : DAW_ROLE_EFFECT;
  dev->keep = data && ((const DAW_BRIDGE_DATA *)data)->fresh;

  if (dev->plugin && setup->host && setup->host->bridge_open) {
    dev->b = setup->host->bridge_open(setup->host->bridge_user, setup, data);
  }

  if (dev->b) {
    dev->seq = atomic_load_explicit(&dev->b->shm->done, memory_order_acquire);
  }
}

static void mark(DAW_BRIDGE *bridge, uint32_t index) {
  if (!bridge->dirty[index]) {
    bridge->dirty[index] = 1;
    bridge->dirty_list[bridge->n_dirty++] = index;
  }
}

void daw_bridge_set_param(void *state, uint32_t index, float value) {
  DEV *dev = state;
  if (dev->b && dev->plugin && index < dev->plugin->n_params && !dev->keep &&
      (!dev->b->known || dev->b->value[index] != value)) {
    dev->b->value[index] = value;
    if (dev->plugin->send[index] == 1) {
      /* not a controller's stand-in */
      mark(dev->b, index);
    }
  }
}

static double norm(const DAW_BRIDGE_PLUGIN *plugin, uint32_t i, float value) {
  double x = plugin->steps[i] > 0 ? (double)value / plugin->steps[i] : value;
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

/* what a block the plugin doesn't answer sounds like: an effect's input
 * as it came, an instrument's silence */
/* `event` at offset into out, after those at or before it (param.c's
 * daw_notes_put: the helper links this file alone) */
static void note_put(DAW_NOTES *out, uint32_t offset, DAW_NOTE_EVENT event) {
  if (!out || out->n == out->cap) {
    return;
  }

  uint32_t idx = out->n;
  while (idx > 0 && out->at[idx - 1].offset > offset) {
    out->at[idx] = out->at[idx - 1];
    idx--;
  }

  out->at[idx] = (DAW_NOTE_AT){offset, event};
  out->n++;
}

/* m8b: a MIDI effect not answering (loading, late, gone): what it had
 * passed on ended, the notes it's given passed through */
static void midi_fallback(DEV *dev, const DAW_PROCESS *proc) {
  for (int k = 0; k < 128 && proc->notes_out; k++) {
    if (dev->out[k]) {
      note_put(proc->notes_out, 0, (DAW_NOTE_EVENT){0, (uint8_t)k, 0, 0});
      dev->out[k] = 0;
    }
  }

  for (uint32_t k = 0; k < proc->n_notes && proc->notes_out; k++) {
    note_put(proc->notes_out, proc->notes[k].offset, proc->notes[k].ev);
  }
}

static void fallback(DEV *dev, const DAW_PROCESS *proc) {
  if (dev->role == DAW_ROLE_MIDI) {
    midi_fallback(dev, proc);
    return;
  }

  if (dev->role == DAW_ROLE_INSTRUMENT) {
    memset(proc->io, 0, (size_t)proc->frames * 2 * sizeof(float));
  }

  for (uint32_t k = 1; k < proc->n_outputs; k++) {
    if (proc->outputs[k].data) {
      memset(proc->outputs[k].data, 0,
             (size_t)proc->frames * 2 * sizeof(float));
    }
  }
}

/* interleaved stereo into a bus of ch channels: a mono one gets the
 * mean, the channels past two silence */
static void put(const DAW_BRIDGE *bridge, uint32_t bus, uint32_t ch,
                const float *src, uint32_t frames) {
  if (ch == 1) {
    float *input = in_of(bridge, bus, 0);
    if (!src) {
      /* an inactive bus: silence */
      memset(input, 0, frames * sizeof(float));
      return;
    }

    for (uint32_t i = 0; i < frames; i++) {
      input[i] = (src[i * 2] + src[i * 2 + 1]) * 0.5f;
    }

    return;
  }

  for (uint32_t c = 0; c < ch && c < DAW_BRIDGE_CHANNELS; c++) {
    float *x = in_of(bridge, bus, c);
    if (c < 2 && src) {
      for (uint32_t i = 0; i < frames; i++) {
        x[i] = src[i * 2 + c];
      }
    }

    else {
      memset(x, 0, frames * sizeof(float));
    }
  }
}

/* a bus of ch channels back as interleaved stereo: a mono one on both */
static void get(const DAW_BRIDGE *bridge, uint32_t bus, uint32_t ch, float *dst,
                uint32_t frames) {
  const float *l = out_of(bridge, bus, 0);
  const float *r = ch > 1 ? out_of(bridge, bus, 1) : l;

  if (!ch) {
    memset(dst, 0, (size_t)frames * 2 * sizeof(float));
    return;
  }

  for (uint32_t i = 0; i < frames; i++) {
    dst[i * 2] = l[i];
    dst[i * 2 + 1] = r[i];
  }
}

/* the block's notes for the plugin: the DAW's, after a note-off for any
 * the plugin still holds that the DAW let go while it was late; a choke
 * as note-offs for everything held */
static void notes(DEV *dev, DAW_BRIDGE_SHM *shm, const DAW_PROCESS *proc) {
  uint32_t count = 0;
  for (uint32_t k = 0; k < proc->n_notes; k++) {
    const DAW_NOTE_EVENT *event = &proc->notes[k].ev;
    if (event->on == DAW_NOTE_CHOKE) {
      memset(dev->held, 0, sizeof dev->held);
    }

    else {
      dev->held[event->pitch & 127] = event->on;
    }
  }

  /* the plugin's view caught up first, at the block's start */
  for (uint32_t k = 0; k < 128 && count < DAW_BRIDGE_NOTES; k++) {
    int ended = dev->sent[k] && !dev->held[k];
    int during = 0; /* a note-off of this block for it comes anyway */

    for (uint32_t j = 0; ended && j < proc->n_notes; j++) {
      during |= proc->notes[j].ev.pitch == k && proc->notes[j].ev.on == 0;
    }

    if (ended && !during) {
      shm->notes[count++] = (DAW_NOTE_AT){0, {0, (uint8_t)k, 0, 0}};
      dev->sent[k] = 0;
    }
  }

  uint8_t on[128];
  memcpy(on, dev->sent, sizeof on);

  for (uint32_t k = 0; k < proc->n_notes && count < DAW_BRIDGE_NOTES; k++) {
    const DAW_NOTE_AT *note_at = &proc->notes[k];
    if (note_at->ev.on == DAW_NOTE_CHOKE) {
      for (uint32_t j = 0; j < 128 && count < DAW_BRIDGE_NOTES; j++) {
        if (on[j]) {
          shm->notes[count++] =
              (DAW_NOTE_AT){note_at->offset, {0, (uint8_t)j, 0, 0}};
          on[j] = 0;
        }
      }

      continue;
    }

    shm->notes[count++] = *note_at;
    on[note_at->ev.pitch & 127] = note_at->ev.on;
  }

  memcpy(dev->sent, on, sizeof on);
  shm->n_notes = count;
}

/* the block's other events as they came: its notes' expressions (m7
 * e5c), poly pressures and SysEx (m8a); past the block's room, dropped */
static void events(DAW_BRIDGE_SHM *shm, const DAW_PROCESS *proc) {
  uint32_t count = 0;
  uint32_t sx = 0;

  for (uint32_t k = 0; k < proc->n_ctls && count < DAW_BRIDGE_EVENTS; k++) {
    const DAW_CTL_EVENT *event = &proc->ctls[k].ev;
    const uint32_t at = proc->ctls[k].offset;

    if (event->kind == DAW_EV_EXPR && event->id && event->number < DAW_EXPRS) {
      shm->events[count++] = (DAW_BRIDGE_EVENT){at, DAW_EV_EXPR, event->id,
                                                event->number, event->value};
    }

    else if (event->kind == DAW_EV_POLY_PRESSURE && event->number < 128) {
      shm->events[count++] = (DAW_BRIDGE_EVENT){
          at, DAW_EV_POLY_PRESSURE, event->id, event->number, event->value};
    }

    else if (event->kind == DAW_EV_SYSEX && event->data && event->len >= 2 &&
             event->len <= DAW_BRIDGE_SYSEX - sx) {
      memcpy(shm->sx + sx, event->data, event->len);
      shm->events[count++] =
          (DAW_BRIDGE_EVENT){at, DAW_EV_SYSEX, sx, event->len, 0.0f};
      sx += event->len;
    }
  }

  shm->n_events = count;
  shm->n_sx = sx;
}

/* the block's parameter changes: what's waiting at its start, then its
 * own at their offsets (one waiting that the block moves again is sent
 * at the start as it stands: still in order) */
static void changes(DEV *dev, DAW_BRIDGE_SHM *shm, const DAW_PROCESS *proc) {
  DAW_BRIDGE *bridge = dev->b;
  const DAW_BRIDGE_PLUGIN *plugin = dev->plugin;

  for (uint32_t k = 0; k < proc->n_params; k++) {
    const uint32_t i = proc->params[k].index;
    if (i < plugin->n_params) {
      bridge->value[i] = proc->params[k].value;
    }
  }

  uint32_t count = 0;
  uint32_t kept = 0;
  /* room kept for the block's own: what doesn't fit waits a block */
  const uint32_t room =
      DAW_BRIDGE_CHANGES - (proc->n_params < DAW_BRIDGE_CHANGES
                                ? proc->n_params
                                : DAW_BRIDGE_CHANGES / 2);

  for (uint32_t k = 0; k < bridge->n_dirty; k++) {
    const uint32_t i = bridge->dirty_list[k];
    if (count < room) {
      if (plugin->send[i]) {
        shm->changes[count++] = (DAW_BRIDGE_CHANGE){
            0, plugin->ids[i], norm(plugin, i, bridge->value[i])};
      }

      bridge->dirty[i] = 0;
    }

    else {
      bridge->dirty_list[kept++] = i;
    }
  }

  bridge->n_dirty = kept;
  for (uint32_t k = 0; k < proc->n_params; k++) {
    const uint32_t i = proc->params[k].index;
    if (i >= plugin->n_params || !plugin->send[i]) {
      continue;
    }

    if (count < DAW_BRIDGE_CHANGES) {
      shm->changes[count++] =
          (DAW_BRIDGE_CHANGE){proc->params[k].offset, plugin->ids[i],
                              norm(plugin, i, proc->params[k].value)};
    }

    else {
      mark(bridge, i);
    }
  }

  /* m8a: a program change, its program parameter's (the bank aside) */
  const int32_t pg = plugin->program;
  for (uint32_t k = 0; pg >= 0 && (uint32_t)pg < plugin->n_params &&
                       k < proc->n_ctls && count < DAW_BRIDGE_CHANGES;
       k++) {
    const DAW_CTL_EVENT *event = &proc->ctls[k].ev;
    if (event->kind == DAW_EV_PROGRAM) {
      const int32_t steps = plugin->steps[pg];
      const float value =
          (float)(event->number < steps ? event->number : steps);

      bridge->value[pg] = value;
      shm->changes[count++] =
          (DAW_BRIDGE_CHANGE){proc->ctls[k].offset, plugin->ids[pg],
                              norm(plugin, (uint32_t)pg, value)};
    }
  }

  shm->n_changes = count;
}

/* the changes a late block brought, kept for the next one */
static void keep(DEV *dev, const DAW_PROCESS *proc) {
  for (uint32_t k = 0; k < proc->n_params; k++) {
    const uint32_t i = proc->params[k].index;
    if (i < dev->plugin->n_params) {
      dev->b->value[i] = proc->params[k].value;
      mark(dev->b, i);
    }
  }

  for (uint32_t k = 0; k < proc->n_notes; k++) {
    const DAW_NOTE_EVENT *event = &proc->notes[k].ev;
    if (event->on == DAW_NOTE_CHOKE) {
      memset(dev->held, 0, sizeof dev->held);
    }

    else {
      dev->held[event->pitch & 127] = event->on;
    }
  }
}

/* the block handed off: 0 when it's done already (no helper, a late
 * answer still out: the fallback) */
int daw_bridge_start(void *state, const DAW_PROCESS *proc) {
  DEV *dev = state;
  DAW_BRIDGE *bridge = dev->b;

  if (!bridge || !atomic_load_explicit(&bridge->ready, memory_order_acquire) ||
      atomic_load_explicit(&bridge->dead, memory_order_relaxed)) {
    fallback(dev, proc); /* still loading (u1d), or gone */
    return 0;
  }

  DAW_BRIDGE_SHM *shm = bridge->shm;
  if (dev->waiting) {
    /* the late block's answer first: still not there, this one's late
     * too */
    if (atomic_load_explicit(&shm->done, memory_order_acquire) != dev->seq) {
      if (bridge->ops->gone(bridge)) {
        atomic_store_explicit(&bridge->dead, 1, memory_order_relaxed);
      }

      else {
        atomic_fetch_add_explicit(&bridge->late, 1, memory_order_relaxed);
      }

      keep(dev, proc);
      fallback(dev, proc);
      return 0;
    }

    dev->waiting = 0;
  }

  const uint32_t frames =
      proc->frames < bridge->max_block ? proc->frames : bridge->max_block;
  shm->frames = bridge->frames = frames;

  if (proc->transport) {
    shm->transport = *proc->transport;
  }

  else {
    memset(&shm->transport, 0, sizeof shm->transport);
  }

  /* the inputs: the main one is io, the rest the plan's buses */
  for (uint32_t k = 0; k < bridge->n_in; k++) {
    const float *src = NULL;
    uint32_t active = 0;

    if (proc->inputs && k < proc->n_inputs) {
      src = proc->inputs[k].active ? proc->inputs[k].data : NULL;
      active = proc->inputs[k].active;
    }

    else if (k == 0 && dev->role != DAW_ROLE_INSTRUMENT) {
      src = proc->io;
      active = 1;
    }

    shm->in_active[k] = active;
    put(bridge, k, bridge->in_ch[k], src, frames);
  }

  notes(dev, shm, proc);
  events(shm, proc);
  changes(dev, shm, proc);
  dev->seq++;
  atomic_store_explicit(&shm->request, dev->seq, memory_order_release);
  bridge->ops->wake(bridge);

  return 1;
}

int daw_bridge_ready(const void *state) {
  const DEV *dev = state;
  return atomic_load_explicit(&dev->b->shm->done, memory_order_acquire) ==
         dev->seq;
}

/* m8b: a MIDI effect's answer, its notes passed on -- checked, the block's
 * mapping being the plugin's to scribble on: in range, in order -- then a
 * choke it was given */
static void midi_out(DEV *dev, const DAW_PROCESS *proc, uint32_t frames) {
  const DAW_BRIDGE_SHM *shm = dev->b->shm;
  uint32_t n_out_notes = shm->n_out_notes;
  n_out_notes = n_out_notes < DAW_BRIDGE_NOTES ? n_out_notes : DAW_BRIDGE_NOTES;
  uint32_t last = 0;

  for (uint32_t k = 0; k < n_out_notes && proc->notes_out; k++) {
    DAW_NOTE_AT note_at = shm->out_notes[k];
    if (note_at.ev.pitch > 127 || note_at.ev.on > 1) {
      continue;
    }

    note_at.offset = note_at.offset < frames ? note_at.offset : frames - 1;
    note_at.offset = note_at.offset > last ? note_at.offset : last;
    last = note_at.offset;
    const float velocity = note_at.ev.velocity;

    note_at.ev.velocity = velocity > 0.0f ? (velocity < 1.0f ? velocity : 1.0f)
                                          : 0.0f; /* NaN: 0 */
    note_at.ev.id = 0;

    if (!note_at.ev.on && !dev->out[note_at.ev.pitch]) {
      continue;
    }

    dev->out[note_at.ev.pitch] +=
        note_at.ev.on ? dev->out[note_at.ev.pitch] < UINT8_MAX : -1;
    note_put(proc->notes_out, note_at.offset, note_at.ev);
  }

  for (uint32_t k = 0; k < proc->n_notes && proc->notes_out; k++) {
    if (proc->notes[k].ev.on == DAW_NOTE_CHOKE) {
      memset(dev->out, 0, sizeof dev->out);
      note_put(proc->notes_out, proc->notes[k].offset, proc->notes[k].ev);
    }
  }
}

void daw_bridge_finish(void *state, const DAW_PROCESS *proc) {
  DEV *dev = state;
  DAW_BRIDGE *bridge = dev->b;
  const int rc = bridge->ops->wait(bridge, dev->seq);

  if (rc <= 0) {
    if (rc < 0) {
      atomic_store_explicit(&bridge->dead, 1, memory_order_relaxed);
    }

    else {
      dev->waiting = 1;
      atomic_fetch_add_explicit(&bridge->late, 1, memory_order_relaxed);
    }

    fallback(dev, proc);
    return;
  }

  atomic_fetch_add_explicit(&bridge->blocks, 1, memory_order_relaxed);
  const uint32_t frames =
      proc->frames < bridge->max_block ? proc->frames : bridge->max_block;

  if (dev->role == DAW_ROLE_MIDI) {
    midi_out(dev, proc, frames);
    return;
  }

  for (uint32_t k = 0; k < proc->n_outputs || (k == 0 && !proc->outputs); k++) {
    float *dst = k == 0 ? proc->io : proc->outputs[k].data;
    if (!dst) {
      continue;
    }

    if (k < bridge->n_out) {
      get(bridge, k, bridge->out_ch[k], dst, frames);
    }

    else {
      memset(dst, 0, (size_t)frames * 2 * sizeof(float));
    }

    if (proc->outputs && k < proc->n_outputs) {
      proc->outputs[k].silence = 0;
    }
  }
}

void daw_bridge_process(void *state, const DAW_PROCESS *proc) {
  if (daw_bridge_start(state, proc)) {
    daw_bridge_finish(state, proc);
  }
}

/* Some plugins say their latency only once they've run with their values
 * (LSP's): live a restart rebuilds the song (d9c), a render can't -- its
 * plan aligns once. So its first question sends the plugin alone one silent
 * block, what's waiting for it among its changes, then reads the figure;
 * nothing else in the plan hears of it. The block moves the plugin's
 * free-running state (LFOs, random generators) 256 frames on before the
 * song starts. */
static void offline_settle(DEV *dev) {
  static const DAW_PROCESS none;
  float silence[256 * 2] = {0};
  DAW_PROCESS proc = none;

  proc.io = silence;
  proc.frames = 256;
  daw_bridge_process(dev, &proc);
}

uint32_t daw_bridge_latency(const void *state) {
  DEV *dev = (DEV *)state;
  if (dev->b && dev->b->offline && !dev->settled &&
      atomic_load_explicit(&dev->b->ready, memory_order_acquire)) {
    dev->settled = 1;
    offline_settle(dev);
  }

  return dev->b ? dev->b->shm->latency : 0;
}

uint32_t daw_bridge_tail(const void *state) {
  const DEV *dev = state;
  return dev->b ? dev->b->shm->tail : 0;
}

void daw_bridge_fini(void *state) {
  DEV *dev = state;
  if (dev->b && dev->host && dev->host->bridge_close) {
    dev->host->bridge_close(dev->host->bridge_user, dev->b);
  }

  dev->b = NULL;
}
