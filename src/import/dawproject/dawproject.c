#include "dawproject_internal.h"

#include "engine/automation.h"
#include "engine/clips.h"

#include "json/buf.h"
#include "json/xml.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the document as a tree ------------------------------------------- */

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

int daw_dp_is(const NODE *n, const char *name) {
  size_t l = strlen(name);
  return n->name_len == l && memcmp(n->name, name, l) == 0;
}

/* attribute k's value as written, or NULL */
const char *daw_dp_attr_raw(const NODE *n, const char *k, size_t *len) {
  CTUI_XML x = {.type = CTUI_XML_OPEN,
                .name = n->name,
                .name_len = n->name_len,
                .attrs = n->attrs,
                .attrs_len = n->attrs_len};
  const char *v;
  return ctui_xml_attr(&x, k, &v, len) ? v : NULL;
}

/* attribute k decoded into out ("" if none); 1 if there was one */
int daw_dp_attr_str(const NODE *n, const char *k, char *out, size_t cap) {
  size_t len;
  const char *v = daw_dp_attr_raw(n, k, &len);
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

int daw_dp_attr_is(const NODE *n, const char *k, const char *want) {
  char v[64];
  return daw_dp_attr_str(n, k, v, sizeof v) && strcmp(v, want) == 0;
}

/* attribute k as a number, def if none or not one (nor finite) */
double daw_dp_attr_num(const NODE *n, const char *k, double def) {
  char v[64], *end;
  if (!daw_dp_attr_str(n, k, v, sizeof v)) {
    return def;
  }
  double d = strtod(v, &end);
  return end != v && isfinite(d) ? d : def;
}

int daw_dp_attr_bool(const NODE *n, const char *k, int def) {
  char v[16];
  if (!daw_dp_attr_str(n, k, v, sizeof v)) {
    return def;
  }
  return strcmp(v, "true") == 0 || strcmp(v, "True") == 0 ||
         strcmp(v, "1") == 0;
}

/* --- the import's state --------------------------------------------- */

int daw_dp_grow(void *arr, size_t *cap, size_t n, size_t elem) {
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
void daw_dp_report(CTX *c, const char *fmt, ...) {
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
  if (!d ||
      !daw_dp_grow(&c->lines, &c->cap_lines, c->n_lines, sizeof *c->lines)) {
    free(d);
    c->failed = 1;
    return;
  }
  strcpy(d, line);
  c->lines[c->n_lines++] = (REPORT_LINE){d, 1};
}

const NODE *daw_dp_node(const CTX *c, int i) { return &c->t.n[i]; }

/* the first child named name, -1 none */
int daw_dp_child(const CTX *c, int parent, const char *name) {
  for (int i = c->t.n[parent].child; i >= 0; i = c->t.n[i].next) {
    if (daw_dp_is(&c->t.n[i], name)) {
      return i;
    }
  }
  return -1;
}

/* --- time --------------------------------------------------------------- */

int64_t daw_dp_clamp_tick(double t) {
  if (!(t > -(double)TICK_LIMIT)) {
    return -TICK_LIMIT;
  }
  return t < (double)TICK_LIMIT ? (int64_t)llround(t) : TICK_LIMIT;
}

/* seconds as frames, clamped as ticks are (a frame per tick at most
 * 1000 BPM's 3 at 48 kHz: well inside 64 bits either way) */
int64_t daw_dp_secs(const CTX *c, double t) {
  const double lim = (double)TICK_LIMIT * 64;
  double f = t * c->p->rate;
  return !(f > -lim) ? -(int64_t)lim
         : f < lim   ? (int64_t)llround(f)
                     : (int64_t)lim;
}

int64_t daw_dp_frame_of(const CTX *c, int64_t tick) {
  return daw_tempo_map_frame(&c->p->tempo, tick);
}

int64_t daw_dp_tick_of(const CTX *c, int64_t frame) {
  return daw_tempo_map_tick(&c->p->tempo, frame);
}

/* content time t's tick */
int64_t daw_dp_at(const CTX *c, MAP m, double t) {
  if (!m.seconds) {
    return daw_dp_clamp_tick((double)m.tick + t * DAW_PPQN);
  }
  double f = (double)m.frame + t * c->p->rate;
  int64_t lim = daw_dp_frame_of(c, TICK_LIMIT);
  return daw_dp_tick_of(c, !(f > (double)-lim) ? -lim
                           : f > (double)lim   ? lim
                                               : (int64_t)llround(f));
}

/* a timeline in seconds (or beats) whose content time t0 is at tick */
MAP daw_dp_map_at(const CTX *c, int seconds, int64_t tick, double t0) {
  MAP m = {seconds, 0, 0};
  if (seconds) {
    m.frame = daw_dp_frame_of(c, tick) - daw_dp_secs(c, t0);
  } else {
    m.tick = daw_dp_clamp_tick((double)tick - t0 * DAW_PPQN);
  }
  return m;
}

/* the unit node sets with attribute k ("timeUnit", "contentTimeUnit"),
 * else inherit (1 seconds, 0 beats) */
int daw_dp_unit(const NODE *n, const char *k, int inherit) {
  char v[16];
  if (!daw_dp_attr_str(n, k, v, sizeof v)) {
    return inherit;
  }
  return strcmp(v, "seconds") == 0 ? 1 : strcmp(v, "beats") == 0 ? 0 : inherit;
}

/* a timeline node in its own unit, its content time 0 where the parent's
 * is */
MAP daw_dp_map_unit(const CTX *c, const NODE *n, MAP parent) {
  int s = daw_dp_unit(n, "timeUnit", parent.seconds);
  return s == parent.seconds ? parent
                             : daw_dp_map_at(c, s, daw_dp_at(c, parent, 0), 0);
}

/* frames over d seconds or beats from tick */
int64_t daw_dp_span_frames(const CTX *c, int seconds, int64_t tick, double d) {
  if (d <= 0) {
    return 0;
  }
  if (seconds) {
    return daw_dp_secs(c, d);
  }
  return daw_dp_frame_of(c, daw_dp_clamp_tick((double)tick + d * DAW_PPQN)) -
         daw_dp_frame_of(c, tick);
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
    daw_dp_report(c, "a time signature over %g: taken as /4", den);
    den = 4;
  }
  double q = num * 4 / den;
  if (!(q >= 1) || q > 64) {
    return 4;
  }
  uint32_t b = (uint32_t)llround(q);
  if (fabs(q - b) > 1e-6) {
    daw_dp_report(c, "%g/%g: a bar of %u beats (the metronome counts quarters)",
                  num, den, b);
  }
  return b;
}

static int by_tick(const void *a, const void *b) {
  const TEMPO_EVENT *x = a, *y = b;
  return x->tick < y->tick ? -1 : x->tick > y->tick;
}

static double bpm_value(const NODE *n) {
  double v = daw_dp_attr_num(n, "value", 120);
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
  int tr = daw_dp_child(c, project, "Transport");
  if (tr >= 0) {
    int t = daw_dp_child(c, tr, "Tempo");
    if (t >= 0) {
      bpm = bpm_value(daw_dp_node(c, t));
    }
    int s = daw_dp_child(c, tr, "TimeSignature");
    if (s >= 0) {
      beats = bar_beats(c, daw_dp_attr_num(daw_dp_node(c, s), "numerator", 4),
                        daw_dp_attr_num(daw_dp_node(c, s), "denominator", 4),
                        &unit);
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
    int pts = daw_dp_child(c, arrangement, kinds[k]);
    if (pts < 0) {
      continue;
    }
    MAP m = daw_dp_map_unit(c, daw_dp_node(c, pts), (MAP){0, 0, 0});
    FOR_CHILDREN(c, pts, i) {
      const NODE *pt = daw_dp_node(c, i);
      TEMPO_EVENT e = {0, 0, 0, 0, 0};
      if (k == 0 && daw_dp_is(pt, "RealPoint")) {
        e.bpm = bpm_value(pt);
        e.ramp = daw_dp_attr_is(pt, "interpolation", "linear");
      } else if (k == 1 && daw_dp_is(pt, "TimeSignaturePoint")) {
        e.beats = bar_beats(c, daw_dp_attr_num(pt, "numerator", 4),
                            daw_dp_attr_num(pt, "denominator", 4), &e.unit);
      } else {
        continue;
      }
      e.tick = daw_dp_at(c, m, daw_dp_attr_num(pt, "time", 0));
      if (e.tick < 0) {
        continue;
      }
      if (!daw_dp_grow(&ev, &cap, n, sizeof *ev)) {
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

void daw_dp_markers(CTX *c, int list, MAP parent) {
  MAP m = daw_dp_map_unit(c, daw_dp_node(c, list), parent);
  FOR_CHILDREN(c, list, i) {
    if (!daw_dp_is(daw_dp_node(c, i), "Marker")) {
      continue;
    }
    char name[256];
    daw_dp_attr_str(daw_dp_node(c, i), "name", name, sizeof name);
    int64_t tick =
        daw_dp_at(c, m, daw_dp_attr_num(daw_dp_node(c, i), "time", 0));
    if (tick >= 0 && !daw_marker_add(c->p, tick, name)) {
      c->failed = 1;
    }
  }
}

/* --- the whole ---------------------------------------------------------- */

/* a metadata.xml field's bytes at most (the rest cut) */
#define META_MAX 4096

int daw_dawproject_metadata(DAW_PROJECT *p, const char *xml, size_t n) {
  static const struct {
    const char *tag;
    DAW_INFO field;
  } TAGS[] = {
      {"Title", DAW_INFO_TITLE},         {"Artist", DAW_INFO_ARTIST},
      {"Album", DAW_INFO_ALBUM},         {"Genre", DAW_INFO_GENRE},
      {"Year", DAW_INFO_YEAR},           {"Comment", DAW_INFO_COMMENT},
      {"Copyright", DAW_INFO_COPYRIGHT}, {"Website", DAW_INFO_URL},
  };
  const size_t n_tags = sizeof TAGS / sizeof TAGS[0];
  CTUI_XML x;
  ctui_xml_init(&x, xml, n);
  int k = ctui_xml_next(&x);
  while (k != CTUI_XML_END && k != CTUI_XML_OPEN) {
    k = ctui_xml_next(&x);
  }
  if (k != CTUI_XML_OPEN || !ctui_xml_is(&x, "MetaData") || x.self) {
    return 1;
  }
  while ((k = ctui_xml_next(&x)) != CTUI_XML_END && k != CTUI_XML_CLOSE) {
    if (k != CTUI_XML_OPEN) {
      continue;
    }
    size_t t = 0;
    while (t < n_tags && !ctui_xml_is(&x, TAGS[t].tag)) {
      t++;
    }
    if (t == n_tags) {
      if (!x.self) {
        ctui_xml_skip(&x);
      }
      continue;
    }
    CTUI_BUF b = {0};
    if (!x.self) {
      ctui_xml_content(&x, 0, &b);
    }
    if (b.len > META_MAX) { /* cut at a character's start */
      size_t cut = META_MAX;
      while (cut && ((unsigned char)b.s[cut] & 0xc0) == 0x80) {
        cut--;
      }
      b.s[cut] = '\0';
    }
    const int ok = daw_project_set_info(p, TAGS[t].field, b.s);
    free(b.s);
    if (!ok) {
      return 0;
    }
  }
  return 1;
}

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
      qsort(t->clips, t->n_clips, sizeof *t->clips, daw_dp_clip_cmp);
    }
    for (size_t k = 1; k < t->n_clips; k++) {
      const DAW_CLIP *a = t->clips[k - 1];
      if (a->start + a->length > t->clips[k]->start) {
        daw_dp_report(c,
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
  if (!daw_dp_is(&c.t.n[0], "Project")) {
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
  int arr = daw_dp_child(&c, 0, "Arrangement");
  tempo(&c, 0, arr);
  int st = daw_dp_child(&c, 0, "Structure");
  int master = 0;
  if (st >= 0) {
    FOR_CHILDREN(&c, st, i) {
      if (daw_dp_is(daw_dp_node(&c, i), "Track")) {
        daw_dp_track(&c, i, -1, &master);
      }
    }
  }
  daw_dp_sends(&c);
  if (arr >= 0) {
    FOR_CHILDREN(&c, arr, i) {
      if (daw_dp_is(daw_dp_node(&c, i), "Lanes")) {
        daw_dp_lanes(&c, i, NULL, (MAP){0, 0, 0});
      } else if (daw_dp_is(daw_dp_node(&c, i), "Markers")) {
        daw_dp_markers(&c, i, (MAP){0, 0, 0});
      }
    }
  }
  int scenes = daw_dp_child(&c, 0, "Scenes");
  if (scenes >= 0 && c.t.n[scenes].child >= 0) {
    daw_dp_report(&c, "scenes (the session view): not imported");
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
