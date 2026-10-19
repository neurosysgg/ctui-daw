#include "dawproject.h"

#include "engine/automation.h"
#include "engine/clips.h"

#include "json/buf.h"
#include "json/xml.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a document past these is refused: a big project (71 tracks, 15000
 * notes) is ~100000 elements */
#define MAX_NODES (4u << 20)
#define MAX_DEPTH 256
/* clips nested in clips: deeper is dropped (and reported) */
#define MAX_CLIP_DEPTH 16
/* a looped MIDI clip's repeats, at most (a beat's loop over 1000 bars),
 * and the shortest loop taken as one (a 1/64 note) */
#define MAX_REPEATS 4096
#define MIN_LOOP_TICKS (DAW_PPQN / 16)
/* times past this many ticks either way are clamped (~1e9 beats) */
#define TICK_LIMIT ((int64_t)1 << 40)
/* a stretch further from 1:1 than this is reported */
#define WARP_TOLERANCE 0.005

/* --- the document as a tree ------------------------------------------- */

typedef struct {
  const char *name, *attrs;
  size_t name_len, attrs_len;
  int child, next, last; /* -1 none */
} NODE;

typedef struct {
  NODE *n;
  size_t len, cap;
} TREE;

static int tree_add(TREE *t, const CTUI_XML *x, int parent) {
  if (t->len == MAX_NODES) {
    return -1;
  }
  if (t->len == t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 1024;
    NODE *g = realloc(t->n, cap * sizeof *g);
    if (!g) {
      return -1;
    }
    t->n = g;
    t->cap = cap;
  }
  int id = (int)t->len++;
  t->n[id] = (NODE){x->name, x->attrs, x->name_len, x->attrs_len, -1, -1, -1};
  if (parent >= 0) {
    NODE *p = &t->n[parent];
    if (p->last >= 0) {
      t->n[p->last].next = id;
    } else {
      p->child = id;
    }
    p->last = id;
  }
  return id;
}

/* the elements of xml; the root is node 0. 0 out of memory, too big or
 * empty */
static int tree_build(TREE *t, const char *xml, size_t n) {
  CTUI_XML x;
  ctui_xml_init(&x, xml, n);
  int stack[MAX_DEPTH];
  int depth = 0;
  for (int k; (k = ctui_xml_next(&x)) != CTUI_XML_END;) {
    if (k == CTUI_XML_OPEN) {
      if (depth == 0 && t->len > 0) {
        continue; /* a second root: ignored */
      }
      int id = tree_add(t, &x, depth ? stack[depth - 1] : -1);
      if (id < 0) {
        return 0;
      }
      if (!x.self && depth < MAX_DEPTH) {
        stack[depth++] = id;
      }
    } else if (k == CTUI_XML_CLOSE) {
      /* up to the element it closes; a stray close closes nothing */
      for (int d = depth - 1; d >= 0; d--) {
        const NODE *o = &t->n[stack[d]];
        if (o->name_len == x.name_len &&
            memcmp(o->name, x.name, x.name_len) == 0) {
          depth = d;
          break;
        }
      }
    }
  }
  return t->len > 0;
}

static int is(const NODE *n, const char *name) {
  size_t l = strlen(name);
  return n->name_len == l && memcmp(n->name, name, l) == 0;
}

/* attribute k's value as written, or NULL */
static const char *attr_raw(const NODE *n, const char *k, size_t *len) {
  CTUI_XML x = {.type = CTUI_XML_OPEN,
                .name = n->name,
                .name_len = n->name_len,
                .attrs = n->attrs,
                .attrs_len = n->attrs_len};
  const char *v;
  return ctui_xml_attr(&x, k, &v, len) ? v : NULL;
}

/* attribute k decoded into out ("" if none); 1 if there was one */
static int attr_str(const NODE *n, const char *k, char *out, size_t cap) {
  size_t len;
  const char *v = attr_raw(n, k, &len);
  out[0] = '\0';
  if (!v) {
    return 0;
  }
  CTUI_BUF b = {0};
  ctui_xml_unescape(v, len, NULL, &b);
  snprintf(out, cap, "%s", b.s ? b.s : "");
  free(b.s);
  return 1;
}

static int attr_is(const NODE *n, const char *k, const char *want) {
  char v[64];
  return attr_str(n, k, v, sizeof v) && strcmp(v, want) == 0;
}

/* attribute k as a number, def if none or not one (nor finite) */
static double attr_num(const NODE *n, const char *k, double def) {
  char v[64], *end;
  if (!attr_str(n, k, v, sizeof v)) {
    return def;
  }
  double d = strtod(v, &end);
  return end != v && isfinite(d) ? d : def;
}

static int attr_bool(const NODE *n, const char *k, int def) {
  char v[16];
  if (!attr_str(n, k, v, sizeof v)) {
    return def;
  }
  return strcmp(v, "true") == 0 || strcmp(v, "True") == 0 ||
         strcmp(v, "1") == 0;
}

/* --- the import's state --------------------------------------------- */

typedef struct {
  char *text;
  unsigned n;
} REPORT_LINE;

/* a track (or its channel) by its XML id: by pointer, a track made
 * later moving the returns along (d5b); NULL the master */
typedef struct {
  char *xml_id;
  const DAW_TRACK *track;
} TRACK_ID;

/* a parameter automation may name (d5c4): a track's mixer's volume, pan
 * or a send's level (DAW_MIXER_*), by its XML id, in its unit */
typedef struct {
  char *xml_id;
  DAW_TRACK *t;
  uint32_t param;
  char unit[16];
} PARAM_ID;

/* a track whose channel's sends are read once every track is there */
typedef struct {
  DAW_TRACK *t;
  int channel;
} SENDER;

typedef struct {
  TREE t;
  DAW_PROJECT *p;
  const DAW_DP_FILES *files;
  REPORT_LINE *lines;
  size_t n_lines, cap_lines;
  TRACK_ID *ids;
  size_t n_ids, cap_ids;
  SENDER *senders;
  size_t n_senders, cap_senders;
  int ret_type[DAW_SENDS]; /* a return's sends so far: 0 none, 1 post, 2 pre */
  PARAM_ID *params;
  size_t n_params, cap_params;
  int64_t end; /* the last clip's end, ticks */
  int failed;  /* out of memory */
} CTX;

static int grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 8;
  void *g = realloc(*(void **)arr, c * elem);
  if (!g) {
    return 0;
  }
  *(void **)arr = g;
  *cap = c;
  return 1;
}

/* a line of the report; the same line again counts up */
__attribute__((format(printf, 2, 3))) static void report(CTX *c,
                                                         const char *fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  for (size_t i = 0; i < c->n_lines; i++) {
    if (strcmp(c->lines[i].text, line) == 0) {
      c->lines[i].n++;
      return;
    }
  }
  char *d = malloc(strlen(line) + 1);
  if (!d || !grow(&c->lines, &c->cap_lines, c->n_lines, sizeof *c->lines)) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, line);
  c->lines[c->n_lines++] = (REPORT_LINE){d, 1};
}

static const NODE *node(const CTX *c, int i) { return &c->t.n[i]; }

/* the first child named name, -1 none */
static int child(const CTX *c, int parent, const char *name) {
  for (int i = c->t.n[parent].child; i >= 0; i = c->t.n[i].next) {
    if (is(&c->t.n[i], name)) {
      return i;
    }
  }
  return -1;
}

#define FOR_CHILDREN(c, parent, i)                                             \
  for (int i = (c)->t.n[(parent)].child; i >= 0; i = (c)->t.n[i].next)

/* --- time --------------------------------------------------------------- */

/* where a timeline's content time 0 is: a tick for beats, a frame for
 * seconds */
typedef struct {
  int seconds;
  int64_t tick, frame;
} MAP;

static int64_t clamp_tick(double t) {
  if (!(t > -(double)TICK_LIMIT)) {
    return -TICK_LIMIT;
  }
  return t < (double)TICK_LIMIT ? (int64_t)llround(t) : TICK_LIMIT;
}

/* seconds as frames, clamped as ticks are (a frame per tick at most
 * 1000 BPM's 3 at 48 kHz: well inside 64 bits either way) */
static int64_t secs(const CTX *c, double t) {
  const double lim = (double)TICK_LIMIT * 64;
  double f = t * c->p->rate;
  return !(f > -lim) ? -(int64_t)lim
         : f < lim   ? (int64_t)llround(f)
                     : (int64_t)lim;
}

static int64_t frame_of(const CTX *c, int64_t tick) {
  return daw_tempo_map_frame(&c->p->tempo, tick);
}

static int64_t tick_of(const CTX *c, int64_t frame) {
  return daw_tempo_map_tick(&c->p->tempo, frame);
}

/* content time t's tick */
static int64_t at(const CTX *c, MAP m, double t) {
  if (!m.seconds) {
    return clamp_tick((double)m.tick + t * DAW_PPQN);
  }
  double f = (double)m.frame + t * c->p->rate;
  int64_t lim = frame_of(c, TICK_LIMIT);
  return tick_of(c, !(f > (double)-lim) ? -lim
                    : f > (double)lim   ? lim
                                        : (int64_t)llround(f));
}

/* a timeline in seconds (or beats) whose content time t0 is at tick */
static MAP map_at(const CTX *c, int seconds, int64_t tick, double t0) {
  MAP m = {seconds, 0, 0};
  if (seconds) {
    m.frame = frame_of(c, tick) - secs(c, t0);
  } else {
    m.tick = clamp_tick((double)tick - t0 * DAW_PPQN);
  }
  return m;
}

/* the unit node sets with attribute k ("timeUnit", "contentTimeUnit"),
 * else inherit (1 seconds, 0 beats) */
static int unit(const NODE *n, const char *k, int inherit) {
  char v[16];
  if (!attr_str(n, k, v, sizeof v)) {
    return inherit;
  }
  return strcmp(v, "seconds") == 0 ? 1 : strcmp(v, "beats") == 0 ? 0 : inherit;
}

/* a timeline node in its own unit, its content time 0 where the parent's
 * is */
static MAP map_unit(const CTX *c, const NODE *n, MAP parent) {
  int s = unit(n, "timeUnit", parent.seconds);
  return s == parent.seconds ? parent : map_at(c, s, at(c, parent, 0), 0);
}

/* frames over d seconds or beats from tick */
static int64_t span_frames(const CTX *c, int seconds, int64_t tick, double d) {
  if (d <= 0) {
    return 0;
  }
  if (seconds) {
    return secs(c, d);
  }
  return frame_of(c, clamp_tick((double)tick + d * DAW_PPQN)) -
         frame_of(c, tick);
}

/* --- the tempo, the signature, markers --------------------------------- */

typedef struct {
  int64_t tick;
  double bpm;     /* 0: unchanged */
  uint32_t beats; /* 0: unchanged */
  uint32_t unit;
  int ramp; /* linear to the next tempo point */
} TEMPO_EVENT;

/* num/den as a meter: itself when a segment can have it (6/8 stays 6/8),
 * else a bar of as many quarters */
static uint32_t bar_beats(CTX *c, double num, double den, uint32_t *unit) {
  *unit = 4;
  if (num == floor(num) && den == floor(den) && num >= 1 && num <= 64 &&
      den >= 1 && den <= 32 &&
      daw_tempo_meter_ok((uint32_t)num, (uint32_t)den)) {
    *unit = (uint32_t)den;
    return (uint32_t)num;
  }
  if (den <= 0) {
    report(c, "a time signature over %g: taken as /4", den);
    den = 4;
  }
  double q = num * 4 / den;
  if (!(q >= 1) || q > 64) {
    return 4;
  }
  uint32_t b = (uint32_t)llround(q);
  if (fabs(q - b) > 1e-6) {
    report(c, "%g/%g: a bar of %u beats (the metronome counts quarters)", num,
           den, b);
  }
  return b;
}

static int by_tick(const void *a, const void *b) {
  const TEMPO_EVENT *x = a, *y = b;
  return x->tick < y->tick ? -1 : x->tick > y->tick;
}

static double bpm_value(const NODE *n) {
  double v = attr_num(n, "value", 120);
  return v >= 1 && v <= 999 ? v : 120;
}

static DAW_TEMPO rate_of(const CTX *c, double bpm) {
  return daw_tempo_bpm((uint32_t)llround(bpm * 1000), c->p->rate);
}

/* Transport and the arrangement's tempo / signature automation into the
 * project's tempo map (stepped) */
static void tempo(CTX *c, int project, int arrangement) {
  double bpm = 120;
  uint32_t beats = 4, unit = 4;
  int tr = child(c, project, "Transport");
  if (tr >= 0) {
    int t = child(c, tr, "Tempo");
    if (t >= 0) {
      bpm = bpm_value(node(c, t));
    }
    int s = child(c, tr, "TimeSignature");
    if (s >= 0) {
      beats = bar_beats(c, attr_num(node(c, s), "numerator", 4),
                        attr_num(node(c, s), "denominator", 4), &unit);
    }
  }
  if (!daw_tempo_map_set_meter(&c->p->tempo, 0, rate_of(c, bpm), beats, unit)) {
    c->failed = 1;
  }
  if (arrangement < 0) {
    return;
  }
  TEMPO_EVENT *ev = NULL;
  size_t n = 0, cap = 0;
  const char *kinds[] = {"TempoAutomation", "TimeSignatureAutomation"};
  for (int k = 0; k < 2; k++) {
    int pts = child(c, arrangement, kinds[k]);
    if (pts < 0) {
      continue;
    }
    MAP m = map_unit(c, node(c, pts), (MAP){0, 0, 0});
    FOR_CHILDREN(c, pts, i) {
      const NODE *pt = node(c, i);
      TEMPO_EVENT e = {0, 0, 0, 0, 0};
      if (k == 0 && is(pt, "RealPoint")) {
        e.bpm = bpm_value(pt);
        e.ramp = attr_is(pt, "interpolation", "linear");
      } else if (k == 1 && is(pt, "TimeSignaturePoint")) {
        e.beats = bar_beats(c, attr_num(pt, "numerator", 4),
                            attr_num(pt, "denominator", 4), &e.unit);
      } else {
        continue;
      }
      e.tick = at(c, m, attr_num(pt, "time", 0));
      if (e.tick < 0) {
        continue;
      }
      if (!grow(&ev, &cap, n, sizeof *ev)) {
        c->failed = 1;
        free(ev);
        return;
      }
      ev[n++] = e;
    }
  }
  if (n > 1) {
    qsort(ev, n, sizeof *ev, by_tick);
  }
  /* a meter change inside a ramp is a point of it: the line's tempo
   * there, ramping on to the next tempo point */
  for (size_t i = 0, last = SIZE_MAX; i < n; i++) {
    if (ev[i].bpm) {
      last = i;
      continue;
    }
    if (last == SIZE_MAX || !ev[last].ramp) {
      continue;
    }
    size_t j = i + 1;
    while (j < n && !ev[j].bpm) {
      j++;
    }
    if (j < n && ev[j].tick > ev[last].tick) {
      const double x = (double)(ev[i].tick - ev[last].tick) /
                       (double)(ev[j].tick - ev[last].tick);
      ev[i].bpm = ev[last].bpm + (ev[j].bpm - ev[last].bpm) * x;
      ev[i].ramp = 1;
    }
  }
  for (size_t i = 0; i < n; i++) {
    bpm = ev[i].bpm ? ev[i].bpm : bpm;
    if (ev[i].beats) {
      beats = ev[i].beats;
      unit = ev[i].unit;
    }
    if (!daw_tempo_map_set_meter(&c->p->tempo, ev[i].tick, rate_of(c, bpm),
                                 beats, unit) ||
        (ev[i].ramp && !daw_tempo_map_set_ramp(&c->p->tempo, ev[i].tick, 1))) {
      c->failed = 1;
    }
  }
  free(ev);
}

static void markers(CTX *c, int list, MAP parent) {
  MAP m = map_unit(c, node(c, list), parent);
  FOR_CHILDREN(c, list, i) {
    if (!is(node(c, i), "Marker")) {
      continue;
    }
    char name[256];
    attr_str(node(c, i), "name", name, sizeof name);
    int64_t tick = at(c, m, attr_num(node(c, i), "time", 0));
    if (tick >= 0 && !daw_marker_add(c->p, tick, name)) {
      c->failed = 1;
    }
  }
}

/* --- devices ------------------------------------------------------------ */

/* a parameter element's value in our unit: "dB", "ms", "ratio", else
 * as it is (Hz, a Q) */
static double param(const CTX *c, int dev, const char *name, const char *want,
                    double def) {
  int i = child(c, dev, name);
  if (i < 0) {
    return def;
  }
  const NODE *p = node(c, i);
  double v = attr_num(p, "value", def);
  char u[32];
  attr_str(p, "unit", u, sizeof u);
  if (!strcmp(want, "dB") && !strcmp(u, "linear")) {
    return v > 0 ? 20 * log10(v) : -150;
  }
  if (!strcmp(want, "ms") && !strcmp(u, "seconds")) {
    return v * 1000;
  }
  if (!strcmp(want, "ratio") && !strcmp(u, "percent")) {
    /* a ratio as the way to infinity: 0 % 1:1, 100 % a limiter */
    return v >= 100 ? 100 : 100 / (100 - v);
  }
  if (!strcmp(want, "ratio") && !strcmp(u, "normalized")) {
    return v >= 1 ? 100 : 1 / (1 - v);
  }
  return v;
}

static int enabled(const CTX *c, int dev) {
  int e = child(c, dev, "Enabled");
  return e < 0 || attr_bool(node(c, e), "value", 1);
}

static void set(DAW_DEVICE *d, const char *name, double v) {
  daw_device_set(d, name, (float)v);
}

static DAW_DEVICE *add(CTX *c, DAW_CHAIN *ch, const char *type) {
  DAW_DEVICE *d = daw_chain_add(ch, type);
  if (!d) {
    c->failed = 1;
  }
  return d;
}

/* the spec's band types as EQ Eight's shapes (eq8.c's SHAPES' order) */
static int band_shape(CTX *c, const char *type, int order, const char *track) {
  if (!strcmp(type, "highPass")) {
    return order > 2 ? 0 : 1;
  }
  if (!strcmp(type, "lowPass")) {
    return order > 2 ? 7 : 6;
  }
  if (!strcmp(type, "lowShelf")) {
    return 2;
  }
  if (!strcmp(type, "highShelf")) {
    return 5;
  }
  if (!strcmp(type, "notch")) {
    return 4;
  }
  if (!strcmp(type, "bandPass")) {
    report(c, "%s: an Equalizer's band pass: a bell", track);
  }
  return 3;
}

static void equalizer(CTX *c, DAW_CHAIN *ch, int dev, const char *track) {
  DAW_DEVICE *d = add(c, ch, "daw.eq8");
  if (!d) {
    return;
  }
  char k[32];
  for (int b = 0; b < 8; b++) {
    snprintf(k, sizeof k, "band%d on", b + 1);
    set(d, k, 0);
  }
  int b = 0;
  FOR_CHILDREN(c, dev, i) {
    if (!is(node(c, i), "Band")) {
      continue;
    }
    if (b == 8) {
      report(c, "%s: an Equalizer of more than 8 bands: the first 8", track);
      break;
    }
    char type[32];
    attr_str(node(c, i), "type", type, sizeof type);
    double order = attr_num(node(c, i), "order", 2);
    int shape = band_shape(c, type, order > 2 ? 4 : 2, track);
    snprintf(k, sizeof k, "band%d on", b + 1);
    set(d, k, enabled(c, i));
    snprintf(k, sizeof k, "band%d shape", b + 1);
    set(d, k, shape);
    snprintf(k, sizeof k, "band%d freq", b + 1);
    set(d, k, param(c, i, "Freq", "Hz", 1000));
    snprintf(k, sizeof k, "band%d gain", b + 1);
    set(d, k, param(c, i, "Gain", "dB", 0));
    snprintf(k, sizeof k, "band%d q", b + 1);
    set(d, k, param(c, i, "Q", "", 0.71));
    b++;
  }
  set(d, "output",
      param(c, dev, "OutputGain", "dB", 0) +
          param(c, dev, "InputGain", "dB", 0));
  d->bypass = !enabled(c, dev);
}

static void dynamics(CTX *c, DAW_CHAIN *ch, int dev, const char *track) {
  const NODE *n = node(c, dev);
  DAW_DEVICE *d;
  if (is(n, "Compressor")) {
    if (!(d = add(c, ch, "daw.compressor"))) {
      return;
    }
    set(d, "threshold", param(c, dev, "Threshold", "dB", -18));
    set(d, "ratio", param(c, dev, "Ratio", "ratio", 4));
    set(d, "attack", param(c, dev, "Attack", "ms", 5));
    set(d, "release", param(c, dev, "Release", "ms", 100));
    set(d, "makeup",
        param(c, dev, "OutputGain", "dB", 0) +
            param(c, dev, "InputGain", "dB", 0));
    int am = child(c, dev, "AutoMakeup");
    if (am >= 0 && attr_bool(node(c, am), "value", 0)) {
      report(c, "%s: a Compressor's auto makeup: off", track);
    }
  } else if (is(n, "NoiseGate")) {
    if (!(d = add(c, ch, "daw.gate"))) {
      return;
    }
    set(d, "threshold", param(c, dev, "Threshold", "dB", -40));
    set(d, "attack", param(c, dev, "Attack", "ms", 0.1));
    set(d, "release", param(c, dev, "Release", "ms", 100));
    /* the range: how far down it closes */
    double range = param(c, dev, "Range", "dB", -100);
    set(d, "floor", range > 0 ? -range : range);
  } else {
    if (!(d = add(c, ch, "daw.limiter"))) {
      return;
    }
    set(d, "gain", param(c, dev, "InputGain", "dB", 0));
    set(d, "ceiling",
        param(c, dev, "Threshold", "dB", -0.3) +
            param(c, dev, "OutputGain", "dB", 0));
    set(d, "release", param(c, dev, "Release", "ms", 50));
  }
  d->bypass = !enabled(c, dev);
}

static const char *plugin_format(const NODE *n) {
  return is(n, "Vst3Plugin")   ? "vst3"
         : is(n, "ClapPlugin") ? "clap"
         : is(n, "Vst2Plugin") ? "vst2"
         : is(n, "AuPlugin")   ? "au"
                               : "builtin";
}

static void plugin(CTX *c, DAW_CHAIN *ch, int dev, DAW_TRACK_KIND kind,
                   const char *track) {
  const NODE *n = node(c, dev);
  char name[256], vendor[256], id[256], role[32];
  attr_str(n, "deviceName", name, sizeof name);
  if (!name[0]) {
    attr_str(n, "name", name, sizeof name);
  }
  attr_str(n, "deviceVendor", vendor, sizeof vendor);
  attr_str(n, "deviceID", id, sizeof id);
  attr_str(n, "deviceRole", role, sizeof role);
  int instrument = !strcmp(role, "instrument") ||
                   (!role[0] && kind == DAW_TRACK_MIDI && ch->n_devices == 0);
  DAW_PLUGIN *pl = daw_plugin_add(c->p, plugin_format(n), name, vendor, id);
  DAW_DEVICE *d =
      pl ? add(c, ch, instrument ? "daw.missing_instrument" : "daw.missing")
         : NULL;
  if (!d) {
    c->failed = 1;
    return;
  }
  d->data = pl;
  d->bypass = !enabled(c, dev);
  if (!strcmp(role, "noteFX")) {
    report(c, "%s: a note effect (%s): in the chain, passing audio", track,
           name);
  }
  int st = child(c, dev, "State");
  if (st >= 0 && c->files && c->files->state) {
    char path[1024];
    attr_str(node(c, st), "path", path, sizeof path);
    if (path[0]) {
      pl->state = c->files->state(c->files->user, path,
                                  attr_bool(node(c, st), "external", 0));
      if (!pl->state) {
        report(c, "a plugin's state missing: %s", path);
      }
    }
  }
  if (!strcmp(pl->format, "vst3")) {
    report(c, "%s",
           "vst3 plugins: played if installed here, else kept as "
           "placeholders");
  } else {
    report(c, "%s plugins: kept as placeholders (only VST3s are hosted)",
           strcmp(pl->format, "builtin") ? pl->format
                                         : "another DAW's built-in");
  }
}

static int is_device(const NODE *n) {
  return is(n, "Vst3Plugin") || is(n, "ClapPlugin") || is(n, "Vst2Plugin") ||
         is(n, "AuPlugin") || is(n, "BuiltinDevice") || is(n, "Device");
}

static void devices(CTX *c, DAW_CHAIN *ch, int parent, DAW_TRACK_KIND kind,
                    const char *track) {
  FOR_CHILDREN(c, parent, i) {
    const NODE *n = node(c, i);
    if (is(n, "Devices")) {
      devices(c, ch, i, kind, track);
    } else if (is(n, "Equalizer")) {
      equalizer(c, ch, i, track);
    } else if (is(n, "Compressor") || is(n, "NoiseGate") || is(n, "Limiter")) {
      dynamics(c, ch, i, track);
    } else if (is_device(n)) {
      plugin(c, ch, i, kind, track);
    }
  }
}

/* --- the tracks --------------------------------------------------------- */

static void id_add(CTX *c, const NODE *n, const DAW_TRACK *track) {
  char id[256];
  if (!attr_str(n, "id", id, sizeof id) || !id[0]) {
    return;
  }
  char *d = malloc(strlen(id) + 1);
  if (!d || !grow(&c->ids, &c->cap_ids, c->n_ids, sizeof *c->ids)) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, id);
  c->ids[c->n_ids++] = (TRACK_ID){d, track};
}

/* the track the id names (a track's or its channel's), -1 the master,
 * -2 none */
static int track_by_id(const CTX *c, const char *id) {
  for (size_t i = 0; i < c->n_ids; i++) {
    if (!strcmp(c->ids[i].xml_id, id)) {
      return c->ids[i].track ? daw_track_index(c->p, c->ids[i].track) : -1;
    }
  }
  return -2;
}

/* parameter element n (if it has an id) as t's mixer param (d5c4) */
static void param_add(CTX *c, int n, DAW_TRACK *t, uint32_t param) {
  char id[256];
  if (n < 0 || !attr_str(node(c, n), "id", id, sizeof id) || !id[0]) {
    return;
  }
  char *d = malloc(strlen(id) + 1);
  if (!d || !grow(&c->params, &c->cap_params, c->n_params, sizeof(PARAM_ID))) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, id);
  PARAM_ID *pi = &c->params[c->n_params++];
  *pi = (PARAM_ID){d, t, param, ""};
  attr_str(node(c, n), "unit", pi->unit, sizeof pi->unit);
}

/* one Send of t's: its level into the return it names; its type the
 * return's Pre / Post (one for all its sends here) */
static void send(CTX *c, DAW_TRACK *t, int s) {
  const NODE *n = node(c, s);
  char dest[256];
  int e = child(c, s, "Enable");
  if (e >= 0 && !attr_bool(node(c, e), "value", 1)) {
    return;
  }
  const int k = attr_str(n, "destination", dest, sizeof dest)
                    ? daw_return_order(c->p, track_by_id(c, dest))
                    : -1;
  if (k < 0) {
    report(c, "sends to something other than a return track: dropped");
    return;
  }
  if (k <= daw_return_order(c->p, daw_track_index(c->p, t))) {
    report(c, "a return's send to itself or one before it: dropped");
    return;
  }
  double g = 1;
  int v = child(c, s, "Volume");
  if (v >= 0) {
    const NODE *vn = node(c, v);
    const double x = attr_num(vn, "value", 1);
    g = attr_is(vn, "unit", "decibel") ? pow(10, x / 20) : (x > 0 ? x : 0);
  }
  t->chain.mixer.send[k] = (float)g;
  param_add(c, v, t, DAW_MIXER_SEND + (uint32_t)k);
  DAW_CHAIN *ret = &c->p->tracks[daw_return_track(c->p, k)]->chain;
  const int pre = attr_is(n, "type", "pre");
  if (!c->ret_type[k]) {
    c->ret_type[k] = 1 + pre;
    ret->pre = pre;
  } else if (c->ret_type[k] != 1 + pre) {
    report(c, "pre and post sends into one return: as its first (%s)",
           ret->pre ? "pre" : "post");
  }
}

/* every track's sends, the returns all there */
static void sends(CTX *c) {
  for (size_t i = 0; i < c->n_senders; i++) {
    const int ch = c->senders[i].channel;
    int ss = child(c, ch, "Sends");
    FOR_CHILDREN(c, ss >= 0 ? ss : ch, s) {
      if (is(node(c, s), "Send")) {
        send(c, c->senders[i].t, s);
      }
    }
  }
}

static void mixer(CTX *c, DAW_CHAIN *ch, int channel) {
  DAW_MIXER *m = &ch->mixer;
  int v = child(c, channel, "Volume");
  if (v >= 0) {
    const NODE *n = node(c, v);
    double x = attr_num(n, "value", 1);
    m->volume = attr_is(n, "unit", "decibel") ? (float)pow(10, x / 20)
                                              : (float)(x > 0 ? x : 0);
  }
  int p = child(c, channel, "Pan");
  if (p >= 0) {
    const NODE *n = node(c, p);
    double x = attr_num(n, "value", 0.5);
    /* normalized: 0 left .. 1 right; else as -1 .. 1 */
    if (attr_is(n, "unit", "normalized") || attr_num(n, "min", 0) >= 0) {
      x = x * 2 - 1;
    }
    m->pan = (float)(x < -1 ? -1 : x > 1 ? 1 : x);
  }
  int mu = child(c, channel, "Mute");
  if (mu >= 0) {
    m->mute = attr_bool(node(c, mu), "value", 0);
  }
  m->solo = attr_bool(node(c, channel), "solo", 0);
}

static void track(CTX *c, int tr, int parent, int *master_seen) {
  const NODE *n = node(c, tr);
  char name[256], content[64], role[32] = "";
  attr_str(n, "name", name, sizeof name);
  attr_str(n, "contentType", content, sizeof content);
  int channel = child(c, tr, "Channel");
  size_t len;
  int dest = 0;
  if (channel >= 0) {
    attr_str(node(c, channel), "role", role, sizeof role);
    dest = attr_raw(node(c, channel), "destination", &len) != NULL;
  }
  int nested = child(c, tr, "Track") >= 0;
  if (!strcmp(role, "master") && !nested && !dest && !*master_seen) {
    /* the project's master */
    *master_seen = 1;
    id_add(c, n, NULL);
    if (channel >= 0) {
      id_add(c, node(c, channel), NULL);
      mixer(c, &c->p->master, channel);
      devices(c, &c->p->master, channel, DAW_TRACK_AUDIO, "the master");
    }
    return;
  }
  DAW_TRACK_KIND kind = nested                       ? DAW_TRACK_GROUP
                        : strstr(content, "notes")   ? DAW_TRACK_MIDI
                        : strstr(content, "audio")   ? DAW_TRACK_AUDIO
                        : !strcmp(content, "tracks") ? DAW_TRACK_GROUP
                                                     : DAW_TRACK_AUDIO;
  if (!strcmp(role, "effect")) {
    /* a return (d5b): in the master, twelve at most */
    if (!nested && parent < 0 && daw_project_returns(c->p) < DAW_SENDS) {
      kind = DAW_TRACK_RETURN;
    } else {
      report(c,
             "return tracks inside a group or past %d: kept as audio "
             "tracks",
             DAW_SENDS);
    }
  }
  if (!name[0]) {
    /* unnamed (DawVert's audio tracks): by kind, numbered */
    const char *k = kind == DAW_TRACK_GROUP  ? "Group"
                    : kind == DAW_TRACK_MIDI ? "MIDI"
                                             : "Audio";
    int same = 1;
    for (size_t i = 0; i < c->p->n_tracks; i++) {
      same += c->p->tracks[i]->kind == kind;
    }
    snprintf(name, sizeof name, "%s %d", k, same);
  }
  DAW_TRACK *t = daw_track_add(c->p, name, kind, parent);
  if (!t) {
    c->failed = 1;
    return;
  }
  int index = daw_track_index(c->p, t);
  id_add(c, n, t);
  if (channel >= 0) {
    id_add(c, node(c, channel), t);
    mixer(c, &t->chain, channel);
    param_add(c, child(c, channel, "Volume"), t, DAW_MIXER_VOLUME);
    param_add(c, child(c, channel, "Pan"), t, DAW_MIXER_PAN);
    devices(c, &t->chain, channel, kind, t->name);
    if (!grow(&c->senders, &c->cap_senders, c->n_senders, sizeof(SENDER))) {
      c->failed = 1;
      return;
    }
    c->senders[c->n_senders++] = (SENDER){t, channel};
  }
  FOR_CHILDREN(c, tr, i) {
    if (is(node(c, i), "Track")) {
      track(c, i, index, master_seen);
    }
  }
}

/* --- clips -------------------------------------------------------------- */

typedef struct {
  int64_t lo, hi;            /* the window, ticks */
  int64_t fade_in, fade_out; /* frames, 0 none set */
  float gain;                /* dB */
  int depth;
} PLACE;

static const PLACE ALL = {-TICK_LIMIT, TICK_LIMIT, 0, 0, 0, 0};

static int clip_cmp(const void *a, const void *b) {
  const DAW_CLIP *x = *(DAW_CLIP *const *)a, *y = *(DAW_CLIP *const *)b;
  return x->start < y->start ? -1 : x->start > y->start;
}

static void grow_end(CTX *c, int64_t end) {
  if (end > c->end) {
    c->end = end;
  }
}

/* an Audio's file, read; NULL (reported) when there's none */
static DAW_SAMPLE *audio_sample(CTX *c, int an, DAW_TRACK *t) {
  if (t->kind != DAW_TRACK_AUDIO) {
    report(c, "%s: audio on a MIDI track: dropped", t->name);
    return NULL;
  }
  int f = child(c, an, "File");
  char path[1024] = "";
  if (f >= 0) {
    attr_str(node(c, f), "path", path, sizeof path);
  }
  if (!path[0]) {
    report(c, "%s: an audio clip without a file", t->name);
    return NULL;
  }
  if (!c->files || !c->files->sample) {
    report(c, "audio clips: no files read");
    return NULL;
  }
  char err[512] = "";
  DAW_SAMPLE *s =
      c->files->sample(c->files->user, c->p, path,
                       attr_bool(node(c, f), "external", 0), err, sizeof err);
  if (!s) {
    report(c, "%s: %s", path, err[0] ? err : "can't be read");
  }
  return s;
}

static int64_t sample_frames(const DAW_SAMPLE *s) {
  return (int64_t)(s->total ? s->total : s->frame_count);
}

/* clip cl's fades and gain from its place, the song grown to its end */
static void finish_audio(CTX *c, DAW_CLIP *cl, PLACE pl) {
  cl->gain = pl.gain;
  const int64_t hi = cl->start + cl->length;
  const int64_t frames = frame_of(c, hi) - frame_of(c, cl->start);
  if (pl.fade_in > 0) {
    cl->fade_in = pl.fade_in < frames ? pl.fade_in : frames;
  }
  if (pl.fade_out > 0) {
    cl->fade_out = pl.fade_out < frames ? pl.fade_out : frames;
  }
  grow_end(c, hi);
}

/* an Audio's file as a clip, its frame 0 sounding at frame origin, cut
 * to the window and the file's end */
static void audio(CTX *c, int an, DAW_TRACK *t, int64_t origin, PLACE pl) {
  DAW_SAMPLE *s = audio_sample(c, an, t);
  if (!s) {
    return;
  }
  int64_t total = sample_frames(s);
  int64_t fs = tick_of(c, origin), fe = tick_of(c, origin + total);
  int64_t lo = pl.lo > fs ? pl.lo : fs, hi = pl.hi;
  if (hi > fe) {
    if (hi - fe > (int64_t)DAW_PPQN * 4 * 64) {
      report(c, "audio clips far past their file's end: cut there");
    }
    hi = fe;
  }
  if (hi <= lo) {
    return;
  }
  int64_t offset = frame_of(c, lo) - origin;
  offset = offset < 0 ? 0 : offset > total ? total : offset;
  DAW_CLIP *cl = daw_clip_add_audio(t, lo, hi - lo, s, offset, c->p->rate);
  if (!cl) {
    c->failed = 1;
    return;
  }
  finish_audio(c, cl, pl);
}

/* a Warp read: its tick on the timeline, its frame of the file */
typedef struct {
  int64_t tick, frame;
} WARP;

/* whether the source's algorithm is ours: speed and pitch together */
static int repitched(const char *alg) {
  return !strcmp(alg, "repitch") || !strcmp(alg, "re-pitch") ||
         !strcmp(alg, "varispeed");
}

/* the BPM thousandths joining warps a and b (frames of a file at rate
 * over ticks), 0 out of the clip view's range (20 .. 999 BPM) or if a
 * stretch is faster than a clip plays or slower than 1/64 */
static uint32_t warp_bpm(const CTX *c, const WARP *w, size_t n, uint32_t rate) {
  for (size_t i = 0; i + 1 < n; i++) {
    const double tl =
        (double)(frame_of(c, w[i + 1].tick) - frame_of(c, w[i].tick));
    const double speed = (double)(w[i + 1].frame - w[i].frame) / tl;
    if (!(speed <= DAW_CLIP_SPEED_MAX && speed >= 1.0 / 64)) {
      return 0;
    }
  }
  const double beats = (double)(w[n - 1].tick - w[0].tick) / DAW_PPQN;
  const double bpm =
      beats * 60.0 * rate / (double)(w[n - 1].frame - w[0].frame);
  return bpm >= 20.0 && bpm <= 999.0 ? (uint32_t)llround(bpm * 1000.0) : 0;
}

/* an Audio's file as a warped clip (d7c): two warps its BPM, more its
 * warp markers too, cut to the window and the file */
static void audio_warped(CTX *c, int an, DAW_TRACK *t, const WARP *w, size_t n,
                         PLACE pl) {
  DAW_SAMPLE *s = audio_sample(c, an, t);
  if (!s) {
    return;
  }
  uint32_t bpm = warp_bpm(c, w, n, s->rate);
  if (!bpm) {
    report(c, "warps too far from their file's speed: at its own speed "
              "from their first");
    audio(c, an, t, frame_of(c, w[0].tick) - w[0].frame, pl);
    return;
  }
  char alg[64];
  if (!attr_str(node(c, an), "algorithm", alg, sizeof alg)) {
    report(c, "warped audio clips: played Re-Pitch (speed and pitch "
              "together; the source names no algorithm)");
  } else if (!repitched(alg)) {
    report(c,
           "warped audio clips: played Re-Pitch (speed and pitch "
           "together; the source's %s kept pitch)",
           alg);
  }
  /* within the tolerance of a steady tempo: that tempo, a copy */
  const DAW_TEMPO_SEG *g = daw_tempo_map_at(&c->p->tempo, w[0].tick);
  const DAW_TEMPO_SEG *g1 = daw_tempo_map_at(&c->p->tempo, w[n - 1].tick);
  const uint32_t steady =
      (uint32_t)llround(60000.0 * s->rate * (double)g->rate.den /
                        ((double)DAW_PPQN * (double)g->rate.num));
  if (n == 2 && g == g1 && fabs((double)bpm / steady - 1) <= WARP_TOLERANCE) {
    bpm = steady;
  }
  /* the map on a clip from tick 0 of the timeline, to find its edges:
   * two warps the first and the BPM */
  DAW_WARP_MARKER *mk = malloc(n * sizeof *mk);
  if (!mk) {
    c->failed = 1;
    return;
  }
  for (size_t i = 0; i < n; i++) {
    mk[i] = (DAW_WARP_MARKER){w[i].tick, w[i].frame};
  }
  DAW_CLIP map = {.sample = s,
                  .warp = 1,
                  .bpm_milli = bpm,
                  .markers = mk,
                  .n_markers = n > 2 ? n : 1};
  const int64_t ts = daw_clip_tick_of(&map, &c->p->tempo, 0);
  const int64_t te = daw_clip_tick_of(&map, &c->p->tempo, sample_frames(s));
  int64_t lo = pl.lo > ts ? pl.lo : ts, hi = pl.hi;
  if (hi > te) {
    if (hi - te > (int64_t)DAW_PPQN * 4 * 64) {
      report(c, "audio clips far past their file's end: cut there");
    }
    hi = te;
  }
  const int64_t offset =
      hi > lo ? daw_clip_offset_at(&map, &c->p->tempo, lo) : 0;
  free(mk);
  if (hi <= lo) {
    return;
  }
  DAW_CLIP *cl = daw_clip_add_audio(t, lo, hi - lo, s, offset, c->p->rate);
  if (!cl) {
    c->failed = 1;
    return;
  }
  cl->warp = 1;
  cl->bpm_milli = bpm;
  /* past two the markers: those in the clip and the one either side
   * (the speed across its edges), at most what a clip holds */
  size_t i0 = 0, i1 = n;
  while (n > 2 && i0 + 1 < n && w[i0 + 1].tick <= lo) {
    i0++;
  }
  while (n > 2 && i1 - 1 > i0 + 1 && w[i1 - 2].tick >= hi) {
    i1--;
  }
  if (n > 2 && i1 - i0 > DAW_CLIP_MARKERS_MAX) {
    report(c, "warps past %d in a clip: the rest at its BPM",
           DAW_CLIP_MARKERS_MAX);
    i1 = i0 + DAW_CLIP_MARKERS_MAX;
  }
  for (size_t i = i0; n > 2 && i < i1; i++) {
    if (daw_clip_marker_add(cl, w[i].tick - lo, w[i].frame) < 0) {
      c->failed = 1; /* in order (read so): only memory */
      return;
    }
  }
  finish_audio(c, cl, pl);
}

/* a Warps: its Audio's file as a warped clip -- two warps in seconds of
 * it or more (d7c) -- else placed by its first warp; the source's
 * algorithm reported when it kept pitch (played Re-Pitch here) */
static void warps(CTX *c, int wn, DAW_TRACK *t, MAP m, PLACE pl) {
  const NODE *wnode = node(c, wn);
  MAP tm = map_unit(c, wnode, m);
  int content_seconds = unit(wnode, "contentTimeUnit", 1);
  size_t n = 0, bad = 0;
  FOR_CHILDREN(c, wn, i) { n += is(node(c, i), "Warp"); }
  WARP *w = n ? malloc(n * sizeof *w) : NULL;
  if (n && !w) {
    c->failed = 1;
    return;
  }
  /* the warps rising in both: one out of order dropped */
  size_t k = 0;
  FOR_CHILDREN(c, wn, i) {
    if (!is(node(c, i), "Warp")) {
      continue;
    }
    WARP v = {at(c, tm, attr_num(node(c, i), "time", 0)),
              content_seconds ? secs(c, attr_num(node(c, i), "contentTime", 0))
                              : 0};
    if (!k || !content_seconds ||
        (v.tick > w[k - 1].tick && v.frame > w[k - 1].frame)) {
      w[k++] = v;
    } else {
      bad++;
    }
  }
  if (!content_seconds) {
    report(c, "warps in beats of content: placed at their first warp");
    k = k ? 1 : 0;
  }
  if (bad) {
    report(c, "warps out of order: dropped");
  }
  int found = 0;
  FOR_CHILDREN(c, wn, i) {
    if (!is(node(c, i), "Audio")) {
      continue;
    }
    found = 1;
    if (k >= 2) {
      audio_warped(c, i, t, w, k, pl);
    } else {
      audio(c, i, t,
            k ? frame_of(c, w[0].tick) - w[0].frame : frame_of(c, at(c, tm, 0)),
            pl);
    }
  }
  if (!found) {
    report(c, "warped content other than audio: dropped");
  }
  free(w);
}

static void content(CTX *c, int parent, DAW_TRACK *t, MAP m, PLACE pl,
                    DAW_CLIP *into, int in_clip);

/* a clip in a window, onto t: a MIDI track's outermost clip is the one
 * made, the clips inside it adding their notes to it */
static void clip(CTX *c, int cn, DAW_TRACK *t, MAP m, PLACE pl,
                 DAW_CLIP *into) {
  const NODE *n = node(c, cn);
  if (pl.depth >= MAX_CLIP_DEPTH) {
    report(c, "clips nested deeper than %d: dropped", MAX_CLIP_DEPTH);
    return;
  }
  if (!attr_bool(n, "enable", 1)) {
    report(c, "disabled clips: dropped");
    return;
  }
  double time = attr_num(n, "time", 0);
  int64_t t0 = at(c, m, time);
  double dur = attr_num(n, "duration", -1);
  int64_t t1 = dur >= 0 ? at(c, m, time + dur) : pl.hi;
  PLACE in = pl;
  in.depth++;
  in.lo = t0 > pl.lo ? t0 : pl.lo;
  in.hi = t1 < pl.hi ? t1 : pl.hi;
  if (in.hi <= in.lo) {
    return;
  }
  int cs = unit(n, "contentTimeUnit", m.seconds);
  double ps = attr_num(n, "playStart", 0);
  if (ps < 0) {
    /* before the content's start (DawVert writes such): from its start */
    report(c, "%s: clips playing from before their content: from its start",
           t->name);
    ps = 0;
  }
  MAP cm = map_at(c, cs, t0, ps);
  int fs = unit(n, "fadeTimeUnit", m.seconds);
  double fi = attr_num(n, "fadeInTime", 0), fo = attr_num(n, "fadeOutTime", 0);
  if (fi > 0) {
    in.fade_in = span_frames(c, fs, in.lo, fi);
  }
  if (fo > 0) {
    in.fade_out = span_frames(c, fs, in.hi, fo);
  }
  if (t->kind == DAW_TRACK_MIDI && !into) {
    into = daw_clip_add(t, in.lo, in.hi - in.lo);
    if (!into) {
      c->failed = 1;
      return;
    }
    grow_end(c, in.hi);
  }
  double ls = attr_num(n, "loopStart", 0), le = attr_num(n, "loopEnd", -1);
  if (le <= ls) {
    content(c, cn, t, cm, in, into, 1);
    return;
  }
  if (t->kind != DAW_TRACK_MIDI) {
    report(c, "looped audio clips: played once");
    int64_t e = at(c, cm, le);
    in.hi = e < in.hi ? e : in.hi;
    if (in.hi > in.lo) {
      content(c, cn, t, cm, in, into, 1);
    }
    return;
  }
  if (at(c, cm, le) - at(c, cm, ls) < MIN_LOOP_TICKS) {
    report(c, "%s: loops shorter than a 1/64 note: played once", t->name);
    content(c, cn, t, cm, in, into, 1);
    return;
  }
  /* the first pass from playStart to the loop's end, then the loop over
   * and over to the clip's end */
  for (int k = 0; k < MAX_REPEATS; k++) {
    if (k == MAX_REPEATS - 1) {
      report(c, "%s: a loop repeated more than %d times: cut there", t->name,
             MAX_REPEATS);
    }
    double shift = k * (le - ls);
    MAP rm = cm;
    if (rm.seconds) {
      rm.frame += secs(c, shift);
    } else {
      rm.tick = clamp_tick((double)rm.tick + shift * DAW_PPQN);
    }
    int64_t lo = at(c, rm, k ? ls : ps), hi = at(c, rm, le);
    if (lo >= in.hi || hi <= lo) {
      break;
    }
    PLACE rep = in;
    rep.lo = lo > in.lo ? lo : in.lo;
    rep.hi = hi < in.hi ? hi : in.hi;
    if (rep.hi > rep.lo) {
      content(c, cn, t, rm, rep, into, 1);
    }
  }
}

/* a clip's gain from its Points on "gain" (the first value), dB */
static float gain_of(CTX *c, int pts, const char *track) {
  int first = -1, n = 0;
  FOR_CHILDREN(c, pts, i) {
    if (is(node(c, i), "RealPoint")) {
      first = first < 0 ? i : first;
      n++;
    }
  }
  if (first < 0) {
    return 0;
  }
  if (n > 1) {
    report(c, "%s: a clip's gain envelope: its first value", track);
  }
  double v = attr_num(node(c, first), "value", 1);
  if (attr_is(node(c, pts), "unit", "decibel")) {
    return (float)v;
  }
  return v > 0 ? (float)(20 * log10(v)) : -150.0f;
}

static void notes(CTX *c, int nn, DAW_TRACK *t, MAP m, PLACE pl,
                  DAW_CLIP *into) {
  if (!into) {
    report(c, "%s: notes on an audio track: dropped", t->name);
    return;
  }
  MAP nm = map_unit(c, node(c, nn), m);
  FOR_CHILDREN(c, nn, i) {
    const NODE *n = node(c, i);
    if (!is(n, "Note")) {
      continue;
    }
    double time = attr_num(n, "time", 0), dur = attr_num(n, "duration", 0);
    int64_t s = at(c, nm, time), e = at(c, nm, time + dur);
    if (s < pl.lo || s >= pl.hi) {
      continue;
    }
    e = e > pl.hi ? pl.hi : e;
    double key = attr_num(n, "key", 60), vel = attr_num(n, "vel", 0.8);
    if (!(key >= 0 && key <= 127)) {
      continue;
    }
    vel = vel < 0 ? 0 : vel > 1 ? 1 : vel;
    if (!daw_clip_note(into, s - into->start, e > s ? e - s : 1, (uint8_t)key,
                       (float)vel)) {
      c->failed = 1;
      return;
    }
    /* per-note expressions: Points with points in them */
    FOR_CHILDREN(c, i, k) {
      if (!is(node(c, k), "Points")) {
        continue;
      }
      FOR_CHILDREN(c, k, q) {
        if (!is(node(c, q), "Target")) {
          int tg = child(c, k, "Target");
          char ex[64] = "";
          if (tg >= 0) {
            attr_str(node(c, tg), "expression", ex, sizeof ex);
          }
          report(c, "per-note expressions (%s): not imported",
                 ex[0] ? ex : "?");
          break;
        }
      }
    }
  }
}

/* a point's value in unit as the mixer param's plain value (dB, pan) */
static float param_value(uint32_t param, const char *unit, double x) {
  if (param == DAW_MIXER_PAN) {
    return (float)(!strcmp(unit, "normalized") ? x * 2 - 1 : x);
  }
  /* a level: in dB, or a linear gain (normalized taken as one) */
  return !strcmp(unit, "decibel") ? (float)x
                                  : daw_mixer_gain_db((float)(x > 0 ? x : 0));
}

/* points of a mixer's parameter into its lane (d5c4): their times by m,
 * a hold a step (the value kept to the next point's tick) */
static void mixer_points(CTX *c, int pn, const PARAM_ID *pid, MAP m) {
  DAW_ENVELOPE *e = daw_env_get(pid->t, DAW_AUTO_MIXER, 0, pid->param);
  if (!e) {
    c->failed = 1;
    return;
  }
  char unit[16];
  if (!attr_str(node(c, pn), "unit", unit, sizeof unit)) {
    snprintf(unit, sizeof unit, "%s", pid->unit);
  }
  const DAW_PARAM_INFO *info = daw_mixer_param(pid->param);
  int64_t held_from = -1;
  float held = 0.0f;
  FOR_CHILDREN(c, pn, i) {
    const NODE *pt = node(c, i);
    if (!is(pt, "RealPoint")) {
      continue;
    }
    const int64_t tick = at(c, m, attr_num(pt, "time", 0));
    const float v = (float)daw_param_to_norm(
        info, param_value(pid->param, unit, attr_num(pt, "value", 0)));
    if (tick < 0) {
      continue;
    }
    if (held_from >= 0 && tick - 1 > held_from &&
        daw_env_insert(e, tick - 1, held) < 0) {
      c->failed = 1;
      return;
    }
    if (daw_env_insert(e, tick, v) < 0) {
      c->failed = 1;
      return;
    }
    const int hold = attr_is(pt, "interpolation", "hold");
    held_from = hold ? tick : -1;
    held = v;
  }
}

static void points(CTX *c, int pn, const DAW_TRACK *t, int in_clip, MAP m) {
  int pts = 0;
  FOR_CHILDREN(c, pn, i) { pts += !is(node(c, i), "Target"); }
  if (!pts) {
    return;
  }
  int tg = child(c, pn, "Target");
  char what[128] = "";
  if (tg >= 0 && !attr_str(node(c, tg), "expression", what, sizeof what)) {
    attr_str(node(c, tg), "parameter", what, sizeof what);
  }
  if (in_clip) {
    report(c, "%s: a clip's %s: not imported", t ? t->name : "?",
           what[0] ? what : "envelope");
    return;
  }
  /* a mixer's volume, pan or send: a lane (d5c4) */
  for (size_t i = 0; tg >= 0 && i < c->n_params; i++) {
    if (!strcmp(c->params[i].xml_id, what)) {
      mixer_points(c, pn, &c->params[i], map_unit(c, node(c, pn), m));
      return;
    }
  }
  report(c,
         "%s: automation (%s): not imported (only a mixer's volume, pan "
         "and sends)",
         t ? t->name : "the arrangement", what[0] ? what : "?");
}

static int gain_points(const CTX *c, int i) {
  int tg = child(c, i, "Target");
  return tg >= 0 && attr_is(node(c, tg), "expression", "gain");
}

static void content(CTX *c, int parent, DAW_TRACK *t, MAP m, PLACE pl,
                    DAW_CLIP *into, int in_clip) {
  /* a level's gain first: Points on "gain" beside the audio */
  FOR_CHILDREN(c, parent, i) {
    if (in_clip && is(node(c, i), "Points") && gain_points(c, i)) {
      pl.gain += gain_of(c, i, t->name);
    }
  }
  FOR_CHILDREN(c, parent, i) {
    const NODE *n = node(c, i);
    if (is(n, "Notes")) {
      notes(c, i, t, m, pl, into);
    } else if (is(n, "Clips")) {
      MAP cm = map_unit(c, n, m);
      FOR_CHILDREN(c, i, k) {
        if (is(node(c, k), "Clip")) {
          clip(c, k, t, cm, pl, into);
        }
      }
    } else if (is(n, "Lanes")) {
      content(c, i, t, map_unit(c, n, m), pl, into, in_clip);
    } else if (is(n, "Warps")) {
      warps(c, i, t, m, pl);
    } else if (is(n, "Audio")) {
      audio(c, i, t, frame_of(c, at(c, map_unit(c, n, m), 0)), pl);
    } else if (is(n, "Points")) {
      if (!(in_clip && gain_points(c, i))) {
        points(c, i, t, in_clip, m);
      }
    } else if (is(n, "Video")) {
      report(c, "video clips: dropped");
    } else if (is(n, "ClipSlot")) {
      report(c, "clip slots (the session view): not imported");
    }
  }
}

/* a track's notes straight on its lane: a clip from the first to the
 * last one's end */
static void bare_notes(CTX *c, int nn, DAW_TRACK *t, MAP m) {
  DAW_CLIP *cl = daw_clip_add(t, 0, 1);
  if (!cl) {
    c->failed = 1;
    return;
  }
  PLACE pl = ALL;
  pl.lo = 0;
  notes(c, nn, t, m, pl, cl);
  if (!cl->n_notes) {
    daw_clip_free(daw_clip_detach(t, t->n_clips - 1));
    return;
  }
  int64_t lo = cl->notes[0].start, hi = 0;
  for (size_t k = 0; k < cl->n_notes; k++) {
    const DAW_NOTE *nt = &cl->notes[k];
    lo = nt->start < lo ? nt->start : lo;
    hi = nt->start + nt->length > hi ? nt->start + nt->length : hi;
  }
  for (size_t k = 0; k < cl->n_notes; k++) {
    cl->notes[k].start -= lo;
  }
  cl->start = lo;
  cl->length = hi - lo;
  grow_end(c, hi);
}

/* whether a lane holds anything: a clip, a note, a point, audio */
static int holds(const CTX *c, int ln) {
  FOR_CHILDREN(c, ln, i) {
    const NODE *e = node(c, i);
    if (is(e, "Clip") || is(e, "Note") || is(e, "Audio") || is(e, "Warp") ||
        is(e, "RealPoint") || is(e, "BoolPoint") || is(e, "IntegerPoint") ||
        is(e, "EnumPoint") || is(e, "Marker") || holds(c, i)) {
      return 1;
    }
  }
  return 0;
}

/* the arrangement's lanes: each names its track */
static void lanes(CTX *c, int ln, DAW_TRACK *t, MAP m) {
  const NODE *n = node(c, ln);
  MAP lm = map_unit(c, n, m);
  char id[256];
  if (attr_str(n, "track", id, sizeof id)) {
    int k = track_by_id(c, id);
    t = k >= 0 ? c->p->tracks[k] : NULL;
    if (k == -1 && holds(c, ln)) {
      report(c, "clips or automation on the master: not imported");
    } else if (k == -2) {
      report(c, "lanes of a track that isn't there: dropped");
    }
  }
  PLACE pl = ALL;
  pl.lo = 0;
  FOR_CHILDREN(c, ln, i) {
    const NODE *e = node(c, i);
    if (is(e, "Lanes")) {
      lanes(c, i, t, lm);
    } else if (is(e, "Markers")) {
      markers(c, i, lm);
    } else if (!t) {
      continue;
    } else if (is(e, "Notes")) {
      if (t->kind == DAW_TRACK_MIDI) {
        bare_notes(c, i, t, lm);
      } else {
        report(c, "%s: notes on an audio track: dropped", t->name);
      }
    } else if (is(e, "Points")) {
      points(c, i, t, 0, lm);
    } else if (is(e, "Clips")) {
      MAP cm = map_unit(c, e, lm);
      FOR_CHILDREN(c, i, k) {
        if (is(node(c, k), "Clip")) {
          clip(c, k, t, cm, pl, NULL);
        }
      }
    } else if (is(e, "Warps")) {
      warps(c, i, t, lm, pl);
    } else if (is(e, "Audio")) {
      audio(c, i, t, frame_of(c, at(c, map_unit(c, e, lm), 0)), pl);
    } else if (is(e, "Video")) {
      report(c, "video clips: dropped");
    }
  }
}

/* --- the whole ---------------------------------------------------------- */

static char *report_text(const CTX *c) {
  CTUI_BUF b = {0};
  for (size_t i = 0; i < c->n_lines; i++) {
    if (c->lines[i].n > 1) {
      ctui_buf_printf(&b, "%s (%ux)\n", c->lines[i].text, c->lines[i].n);
    } else {
      ctui_buf_printf(&b, "%s\n", c->lines[i].text);
    }
  }
  if (!b.s) {
    ctui_buf_add(&b, "", 0);
  }
  return b.s;
}

static void ctx_free(CTX *c) {
  free(c->t.n);
  for (size_t i = 0; i < c->n_lines; i++) {
    free(c->lines[i].text);
  }
  free(c->lines);
  for (size_t i = 0; i < c->n_ids; i++) {
    free(c->ids[i].xml_id);
  }
  free(c->ids);
  free(c->senders);
  for (size_t i = 0; i < c->n_params; i++) {
    free(c->params[i].xml_id);
  }
  free(c->params);
}

static void overlaps(CTX *c) {
  for (size_t i = 0; i < c->p->n_tracks; i++) {
    DAW_TRACK *t = c->p->tracks[i];
    if (t->n_clips > 1) {
      qsort(t->clips, t->n_clips, sizeof *t->clips, clip_cmp);
    }
    for (size_t k = 1; k < t->n_clips; k++) {
      const DAW_CLIP *a = t->clips[k - 1];
      if (a->start + a->length > t->clips[k]->start) {
        report(c,
               "%s: overlapping clips (from several lanes): kept as "
               "they are",
               t->name);
        break;
      }
    }
  }
}

DAW_PROJECT *daw_dawproject_parse(const char *xml, size_t n, uint32_t rate,
                                  const DAW_DP_FILES *files, char **report_out,
                                  char *err, size_t errlen) {
  CTX c = {.files = files};
  *report_out = NULL;
  if (!tree_build(&c.t, xml, n)) {
    snprintf(err, errlen, "%s",
             c.t.len ? "out of memory, or too big" : "no XML in it");
    ctx_free(&c);
    return NULL;
  }
  if (!is(&c.t.n[0], "Project")) {
    snprintf(err, errlen, "not a DAWproject (its root isn't <Project>)");
    ctx_free(&c);
    return NULL;
  }
  c.p = daw_project_new(rate);
  if (!c.p) {
    snprintf(err, errlen, "out of memory");
    ctx_free(&c);
    return NULL;
  }
  int arr = child(&c, 0, "Arrangement");
  tempo(&c, 0, arr);
  int st = child(&c, 0, "Structure");
  int master = 0;
  if (st >= 0) {
    FOR_CHILDREN(&c, st, i) {
      if (is(node(&c, i), "Track")) {
        track(&c, i, -1, &master);
      }
    }
  }
  sends(&c);
  if (arr >= 0) {
    FOR_CHILDREN(&c, arr, i) {
      if (is(node(&c, i), "Lanes")) {
        lanes(&c, i, NULL, (MAP){0, 0, 0});
      } else if (is(node(&c, i), "Markers")) {
        markers(&c, i, (MAP){0, 0, 0});
      }
    }
  }
  int scenes = child(&c, 0, "Scenes");
  if (scenes >= 0 && c.t.n[scenes].child >= 0) {
    report(&c, "scenes (the session view): not imported");
  }
  overlaps(&c);
  if (c.end > c.p->length) {
    c.p->length = c.end;
  }
  char *text = c.failed ? NULL : report_text(&c);
  ctx_free(&c);
  if (!text) {
    snprintf(err, errlen, "out of memory");
    daw_project_free(c.p);
    return NULL;
  }
  *report_out = text;
  return c.p;
}
