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
static float *audio(DAW_BRIDGE_SHM *s, uint32_t at, uint32_t max_block) {
  size_t head = (sizeof(DAW_BRIDGE_SHM) + 63) & ~(size_t)63;
  return (float *)((char *)s + head) + (size_t)at * max_block;
}

float *daw_bridge_in(DAW_BRIDGE_SHM *s, uint32_t bus, uint32_t ch) {
  return audio(s, bus * DAW_BRIDGE_CHANNELS + ch, s->max_block);
}

float *daw_bridge_out(DAW_BRIDGE_SHM *s, uint32_t bus, uint32_t ch) {
  return audio(s, (DAW_MAX_BUSES + bus) * DAW_BRIDGE_CHANNELS + ch,
               s->max_block);
}

void daw_bridge_take_buses(DAW_BRIDGE *b) {
  const DAW_BRIDGE_SHM *s = b->shm;
  b->n_in = s->n_in < DAW_MAX_BUSES ? s->n_in : DAW_MAX_BUSES;
  b->n_out = s->n_out < DAW_MAX_BUSES ? s->n_out : DAW_MAX_BUSES;
  for (uint32_t k = 0; k < DAW_MAX_BUSES; k++) {
    const uint32_t in = s->in_ch[k], out = s->out_ch[k];
    b->in_ch[k] = in < DAW_BRIDGE_CHANNELS ? in : DAW_BRIDGE_CHANNELS;
    b->out_ch[k] = out < DAW_BRIDGE_CHANNELS ? out : DAW_BRIDGE_CHANNELS;
  }
}

/* a channel's audio by b's own stride (daw_bridge_in / out read the block's) */
static float *in_of(const DAW_BRIDGE *b, uint32_t bus, uint32_t ch) {
  return audio(b->shm, bus * DAW_BRIDGE_CHANNELS + ch, b->max_block);
}

static float *out_of(const DAW_BRIDGE *b, uint32_t bus, uint32_t ch) {
  return in_of(b, DAW_MAX_BUSES + bus, ch);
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

size_t daw_bridge_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(DEV);
}

DAW_BRIDGE *daw_bridge_of(void *st) { return ((DEV *)st)->b; }

void daw_bridge_init(void *st, const DAW_SETUP *s, const void *data) {
  DEV *d = st;
  d->host = s->host;
  d->plugin = s->type ? s->type->plugin : NULL;
  d->role = s->type ? s->type->role : DAW_ROLE_EFFECT;
  d->keep = data && ((const DAW_BRIDGE_DATA *)data)->fresh;
  if (d->plugin && s->host && s->host->bridge_open) {
    d->b = s->host->bridge_open(s->host->bridge_user, s, data);
  }
  if (d->b) {
    d->seq = atomic_load_explicit(&d->b->shm->done, memory_order_acquire);
  }
}

static void mark(DAW_BRIDGE *b, uint32_t index) {
  if (!b->dirty[index]) {
    b->dirty[index] = 1;
    b->dirty_list[b->n_dirty++] = index;
  }
}

void daw_bridge_set_param(void *st, uint32_t index, float value) {
  DEV *d = st;
  if (d->b && d->plugin && index < d->plugin->n_params && !d->keep &&
      (!d->b->known || d->b->value[index] != value)) {
    d->b->value[index] = value;
    if (d->plugin->send[index] == 1) { /* not a controller's stand-in */
      mark(d->b, index);
    }
  }
}

static double norm(const DAW_BRIDGE_PLUGIN *pl, uint32_t i, float v) {
  double x = pl->steps[i] > 0 ? (double)v / pl->steps[i] : v;
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

/* what a block the plugin doesn't answer sounds like: an effect's input
 * as it came, an instrument's silence */
/* ev at offset into out, after those at or before it (param.c's
 * daw_notes_put: the helper links this file alone) */
static void note_put(DAW_NOTES *out, uint32_t offset, DAW_NOTE_EVENT ev) {
  if (!out || out->n == out->cap) {
    return;
  }
  uint32_t k = out->n;
  while (k > 0 && out->at[k - 1].offset > offset) {
    out->at[k] = out->at[k - 1];
    k--;
  }
  out->at[k] = (DAW_NOTE_AT){offset, ev};
  out->n++;
}

/* m8b: a MIDI effect not answering (loading, late, gone): what it had
 * passed on ended, the notes it's given passed through */
static void midi_fallback(DEV *d, const DAW_PROCESS *p) {
  for (int k = 0; k < 128 && p->notes_out; k++) {
    if (d->out[k]) {
      note_put(p->notes_out, 0, (DAW_NOTE_EVENT){0, (uint8_t)k, 0, 0});
      d->out[k] = 0;
    }
  }
  for (uint32_t k = 0; k < p->n_notes && p->notes_out; k++) {
    note_put(p->notes_out, p->notes[k].offset, p->notes[k].ev);
  }
}

static void fallback(DEV *d, const DAW_PROCESS *p) {
  if (d->role == DAW_ROLE_MIDI) {
    midi_fallback(d, p);
    return;
  }
  if (d->role == DAW_ROLE_INSTRUMENT) {
    memset(p->io, 0, (size_t)p->frames * 2 * sizeof(float));
  }
  for (uint32_t k = 1; k < p->n_outputs; k++) {
    if (p->outputs[k].data) {
      memset(p->outputs[k].data, 0, (size_t)p->frames * 2 * sizeof(float));
    }
  }
}

/* interleaved stereo into a bus of ch channels: a mono one gets the
 * mean, the channels past two silence */
static void put(const DAW_BRIDGE *b, uint32_t bus, uint32_t ch,
                const float *src, uint32_t frames) {
  if (ch == 1) {
    float *m = in_of(b, bus, 0);
    if (!src) { /* an inactive bus: silence */
      memset(m, 0, frames * sizeof(float));
      return;
    }
    for (uint32_t i = 0; i < frames; i++) {
      m[i] = (src[i * 2] + src[i * 2 + 1]) * 0.5f;
    }
    return;
  }
  for (uint32_t c = 0; c < ch && c < DAW_BRIDGE_CHANNELS; c++) {
    float *x = in_of(b, bus, c);
    if (c < 2 && src) {
      for (uint32_t i = 0; i < frames; i++) {
        x[i] = src[i * 2 + c];
      }
    } else {
      memset(x, 0, frames * sizeof(float));
    }
  }
}

/* a bus of ch channels back as interleaved stereo: a mono one on both */
static void get(const DAW_BRIDGE *b, uint32_t bus, uint32_t ch, float *dst,
                uint32_t frames) {
  const float *l = out_of(b, bus, 0);
  const float *r = ch > 1 ? out_of(b, bus, 1) : l;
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
static void notes(DEV *d, DAW_BRIDGE_SHM *s, const DAW_PROCESS *p) {
  uint32_t n = 0;
  for (uint32_t k = 0; k < p->n_notes; k++) {
    const DAW_NOTE_EVENT *ev = &p->notes[k].ev;
    if (ev->on == DAW_NOTE_CHOKE) {
      memset(d->held, 0, sizeof d->held);
    } else {
      d->held[ev->pitch & 127] = ev->on;
    }
  }
  /* the plugin's view caught up first, at the block's start */
  for (uint32_t k = 0; k < 128 && n < DAW_BRIDGE_NOTES; k++) {
    int ended = d->sent[k] && !d->held[k];
    int during = 0; /* a note-off of this block for it comes anyway */
    for (uint32_t j = 0; ended && j < p->n_notes; j++) {
      during |= p->notes[j].ev.pitch == k && p->notes[j].ev.on == 0;
    }
    if (ended && !during) {
      s->notes[n++] = (DAW_NOTE_AT){0, {0, (uint8_t)k, 0, 0}};
      d->sent[k] = 0;
    }
  }
  uint8_t on[128];
  memcpy(on, d->sent, sizeof on);
  for (uint32_t k = 0; k < p->n_notes && n < DAW_BRIDGE_NOTES; k++) {
    const DAW_NOTE_AT *e = &p->notes[k];
    if (e->ev.on == DAW_NOTE_CHOKE) {
      for (uint32_t j = 0; j < 128 && n < DAW_BRIDGE_NOTES; j++) {
        if (on[j]) {
          s->notes[n++] = (DAW_NOTE_AT){e->offset, {0, (uint8_t)j, 0, 0}};
          on[j] = 0;
        }
      }
      continue;
    }
    s->notes[n++] = *e;
    on[e->ev.pitch & 127] = e->ev.on;
  }
  memcpy(d->sent, on, sizeof on);
  s->n_notes = n;
}

/* the block's other events as they came: its notes' expressions (m7
 * e5c), poly pressures and SysEx (m8a); past the block's room, dropped */
static void events(DAW_BRIDGE_SHM *s, const DAW_PROCESS *p) {
  uint32_t n = 0, sx = 0;
  for (uint32_t k = 0; k < p->n_ctls && n < DAW_BRIDGE_EVENTS; k++) {
    const DAW_CTL_EVENT *c = &p->ctls[k].ev;
    const uint32_t at = p->ctls[k].offset;
    if (c->kind == DAW_EV_EXPR && c->id && c->number < DAW_EXPRS) {
      s->events[n++] =
          (DAW_BRIDGE_EVENT){at, DAW_EV_EXPR, c->id, c->number, c->value};
    } else if (c->kind == DAW_EV_POLY_PRESSURE && c->number < 128) {
      s->events[n++] = (DAW_BRIDGE_EVENT){at, DAW_EV_POLY_PRESSURE, c->id,
                                          c->number, c->value};
    } else if (c->kind == DAW_EV_SYSEX && c->data && c->len >= 2 &&
               c->len <= DAW_BRIDGE_SYSEX - sx) {
      memcpy(s->sx + sx, c->data, c->len);
      s->events[n++] = (DAW_BRIDGE_EVENT){at, DAW_EV_SYSEX, sx, c->len, 0.0f};
      sx += c->len;
    }
  }
  s->n_events = n;
  s->n_sx = sx;
}

/* the block's parameter changes: what's waiting at its start, then its
 * own at their offsets (one waiting that the block moves again is sent
 * at the start as it stands: still in order) */
static void changes(DEV *d, DAW_BRIDGE_SHM *s, const DAW_PROCESS *p) {
  DAW_BRIDGE *b = d->b;
  const DAW_BRIDGE_PLUGIN *pl = d->plugin;
  for (uint32_t k = 0; k < p->n_params; k++) {
    const uint32_t i = p->params[k].index;
    if (i < pl->n_params) {
      b->value[i] = p->params[k].value;
    }
  }
  uint32_t n = 0, kept = 0;
  /* room kept for the block's own: what doesn't fit waits a block */
  const uint32_t room =
      DAW_BRIDGE_CHANGES -
      (p->n_params < DAW_BRIDGE_CHANGES ? p->n_params : DAW_BRIDGE_CHANGES / 2);
  for (uint32_t k = 0; k < b->n_dirty; k++) {
    const uint32_t i = b->dirty_list[k];
    if (n < room) {
      if (pl->send[i]) {
        s->changes[n++] =
            (DAW_BRIDGE_CHANGE){0, pl->ids[i], norm(pl, i, b->value[i])};
      }
      b->dirty[i] = 0;
    } else {
      b->dirty_list[kept++] = i;
    }
  }
  b->n_dirty = kept;
  for (uint32_t k = 0; k < p->n_params; k++) {
    const uint32_t i = p->params[k].index;
    if (i >= pl->n_params || !pl->send[i]) {
      continue;
    }
    if (n < DAW_BRIDGE_CHANGES) {
      s->changes[n++] = (DAW_BRIDGE_CHANGE){p->params[k].offset, pl->ids[i],
                                            norm(pl, i, p->params[k].value)};
    } else {
      mark(b, i);
    }
  }
  /* m8a: a program change, its program parameter's (the bank aside) */
  const int32_t pg = pl->program;
  for (uint32_t k = 0; pg >= 0 && (uint32_t)pg < pl->n_params &&
                       k < p->n_ctls && n < DAW_BRIDGE_CHANGES;
       k++) {
    const DAW_CTL_EVENT *c = &p->ctls[k].ev;
    if (c->kind == DAW_EV_PROGRAM) {
      const int32_t steps = pl->steps[pg];
      const float v = (float)(c->number < steps ? c->number : steps);
      b->value[pg] = v;
      s->changes[n++] = (DAW_BRIDGE_CHANGE){p->ctls[k].offset, pl->ids[pg],
                                            norm(pl, (uint32_t)pg, v)};
    }
  }
  s->n_changes = n;
}

/* the changes a late block brought, kept for the next one */
static void keep(DEV *d, const DAW_PROCESS *p) {
  for (uint32_t k = 0; k < p->n_params; k++) {
    const uint32_t i = p->params[k].index;
    if (i < d->plugin->n_params) {
      d->b->value[i] = p->params[k].value;
      mark(d->b, i);
    }
  }
  for (uint32_t k = 0; k < p->n_notes; k++) {
    const DAW_NOTE_EVENT *ev = &p->notes[k].ev;
    if (ev->on == DAW_NOTE_CHOKE) {
      memset(d->held, 0, sizeof d->held);
    } else {
      d->held[ev->pitch & 127] = ev->on;
    }
  }
}

/* the block handed off: 0 when it's done already (no helper, a late
 * answer still out: the fallback) */
int daw_bridge_start(void *st, const DAW_PROCESS *p) {
  DEV *d = st;
  DAW_BRIDGE *b = d->b;
  if (!b || !atomic_load_explicit(&b->ready, memory_order_acquire) ||
      atomic_load_explicit(&b->dead, memory_order_relaxed)) {
    fallback(d, p); /* still loading (u1d), or gone */
    return 0;
  }
  DAW_BRIDGE_SHM *s = b->shm;
  if (d->waiting) {
    /* the late block's answer first: still not there, this one's late
     * too */
    if (atomic_load_explicit(&s->done, memory_order_acquire) != d->seq) {
      if (b->ops->gone(b)) {
        atomic_store_explicit(&b->dead, 1, memory_order_relaxed);
      } else {
        atomic_fetch_add_explicit(&b->late, 1, memory_order_relaxed);
      }
      keep(d, p);
      fallback(d, p);
      return 0;
    }
    d->waiting = 0;
  }
  const uint32_t frames = p->frames < b->max_block ? p->frames : b->max_block;
  s->frames = b->frames = frames;
  if (p->transport) {
    s->transport = *p->transport;
  } else {
    memset(&s->transport, 0, sizeof s->transport);
  }
  /* the inputs: the main one is io, the rest the plan's buses */
  for (uint32_t k = 0; k < b->n_in; k++) {
    const float *src = NULL;
    uint32_t active = 0;
    if (p->inputs && k < p->n_inputs) {
      src = p->inputs[k].active ? p->inputs[k].data : NULL;
      active = p->inputs[k].active;
    } else if (k == 0 && d->role != DAW_ROLE_INSTRUMENT) {
      src = p->io;
      active = 1;
    }
    s->in_active[k] = active;
    put(b, k, b->in_ch[k], src, frames);
  }
  notes(d, s, p);
  events(s, p);
  changes(d, s, p);
  d->seq++;
  atomic_store_explicit(&s->request, d->seq, memory_order_release);
  b->ops->wake(b);
  return 1;
}

int daw_bridge_ready(const void *st) {
  const DEV *d = st;
  return atomic_load_explicit(&d->b->shm->done, memory_order_acquire) == d->seq;
}

/* m8b: a MIDI effect's answer, its notes passed on -- checked, the block's
 * mapping being the plugin's to scribble on: in range, in order -- then a
 * choke it was given */
static void midi_out(DEV *d, const DAW_PROCESS *p, uint32_t frames) {
  const DAW_BRIDGE_SHM *s = d->b->shm;
  uint32_t n = s->n_out_notes;
  n = n < DAW_BRIDGE_NOTES ? n : DAW_BRIDGE_NOTES;
  uint32_t last = 0;
  for (uint32_t k = 0; k < n && p->notes_out; k++) {
    DAW_NOTE_AT a = s->out_notes[k];
    if (a.ev.pitch > 127 || a.ev.on > 1) {
      continue;
    }
    a.offset = a.offset < frames ? a.offset : frames - 1;
    a.offset = a.offset > last ? a.offset : last;
    last = a.offset;
    const float v = a.ev.velocity;
    a.ev.velocity = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; /* NaN: 0 */
    a.ev.id = 0;
    if (!a.ev.on && !d->out[a.ev.pitch]) {
      continue;
    }
    d->out[a.ev.pitch] += a.ev.on ? d->out[a.ev.pitch] < UINT8_MAX : -1;
    note_put(p->notes_out, a.offset, a.ev);
  }
  for (uint32_t k = 0; k < p->n_notes && p->notes_out; k++) {
    if (p->notes[k].ev.on == DAW_NOTE_CHOKE) {
      memset(d->out, 0, sizeof d->out);
      note_put(p->notes_out, p->notes[k].offset, p->notes[k].ev);
    }
  }
}

void daw_bridge_finish(void *st, const DAW_PROCESS *p) {
  DEV *d = st;
  DAW_BRIDGE *b = d->b;
  const int r = b->ops->wait(b, d->seq);
  if (r <= 0) {
    if (r < 0) {
      atomic_store_explicit(&b->dead, 1, memory_order_relaxed);
    } else {
      d->waiting = 1;
      atomic_fetch_add_explicit(&b->late, 1, memory_order_relaxed);
    }
    fallback(d, p);
    return;
  }
  atomic_fetch_add_explicit(&b->blocks, 1, memory_order_relaxed);
  const uint32_t frames = p->frames < b->max_block ? p->frames : b->max_block;
  if (d->role == DAW_ROLE_MIDI) {
    midi_out(d, p, frames);
    return;
  }
  for (uint32_t k = 0; k < p->n_outputs || (k == 0 && !p->outputs); k++) {
    float *dst = k == 0 ? p->io : p->outputs[k].data;
    if (!dst) {
      continue;
    }
    if (k < b->n_out) {
      get(b, k, b->out_ch[k], dst, frames);
    } else {
      memset(dst, 0, (size_t)frames * 2 * sizeof(float));
    }
    if (p->outputs && k < p->n_outputs) {
      p->outputs[k].silence = 0;
    }
  }
}

void daw_bridge_process(void *st, const DAW_PROCESS *p) {
  if (daw_bridge_start(st, p)) {
    daw_bridge_finish(st, p);
  }
}

/* Some plugins say their latency only once they've run with their values
 * (LSP's): live a restart rebuilds the song (d9c), a render can't -- its
 * plan aligns once. So its first question sends the plugin alone one silent
 * block, what's waiting for it among its changes, then reads the figure;
 * nothing else in the plan hears of it. The block moves the plugin's
 * free-running state (LFOs, random generators) 256 frames on before the
 * song starts. */
static void offline_settle(DEV *d) {
  static const DAW_PROCESS none;
  float silence[256 * 2] = {0};
  DAW_PROCESS p = none;
  p.io = silence;
  p.frames = 256;
  daw_bridge_process(d, &p);
}

uint32_t daw_bridge_latency(const void *st) {
  DEV *d = (DEV *)st;
  if (d->b && d->b->offline && !d->settled &&
      atomic_load_explicit(&d->b->ready, memory_order_acquire)) {
    d->settled = 1;
    offline_settle(d);
  }
  return d->b ? d->b->shm->latency : 0;
}

uint32_t daw_bridge_tail(const void *st) {
  const DEV *d = st;
  return d->b ? d->b->shm->tail : 0;
}

void daw_bridge_fini(void *st) {
  DEV *d = st;
  if (d->b && d->host && d->host->bridge_close) {
    d->host->bridge_close(d->host->bridge_user, d->b);
  }
  d->b = NULL;
}
