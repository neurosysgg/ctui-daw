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

static int tree_add(TREE *tree, const CTUI_XML *xml_reader, int parent) {
  if (tree->len == MAX_NODES) {
    return -1;
  }

  if (tree->len == tree->cap) {
    size_t cap = tree->cap ? tree->cap * 2 : 1024;
    NODE *grown = realloc(tree->n, cap * sizeof *grown);

    if (!grown) {
      return -1;
    }

    tree->n = grown;
    tree->cap = cap;
  }

  int id = (int)tree->len++;
  tree->n[id] = (NODE){xml_reader->name,
                       xml_reader->attrs,
                       xml_reader->name_len,
                       xml_reader->attrs_len,
                       -1,
                       -1,
                       -1};

  if (parent >= 0) {
    NODE *node = &tree->n[parent];
    if (node->last >= 0) {
      tree->n[node->last].next = id;
    }

    else {
      node->child = id;
    }

    node->last = id;
  }

  return id;
}

/* the elements of xml; the root is node 0. 0 out of memory, too big or
 * empty */
static int tree_build(TREE *tree, const char *xml, size_t len) {
  CTUI_XML xml_reader;
  ctui_xml_init(&xml_reader, xml, len);

  int stack[MAX_DEPTH];
  int depth = 0;

  for (int k; (k = ctui_xml_next(&xml_reader)) != CTUI_XML_END;) {
    if (k == CTUI_XML_OPEN) {
      if (depth == 0 && tree->len > 0) {
        continue; /* a second root: ignored */
      }

      int id = tree_add(tree, &xml_reader, depth ? stack[depth - 1] : -1);
      if (id < 0) {
        return 0;
      }

      if (!xml_reader.self && depth < MAX_DEPTH) {
        stack[depth++] = id;
      }
    }

    else if (k == CTUI_XML_CLOSE) {
      /* up to the element it closes; a stray close closes nothing */
      for (int level = depth - 1; level >= 0; level--) {
        const NODE *node = &tree->n[stack[level]];
        if (node->name_len == xml_reader.name_len &&
            memcmp(node->name, xml_reader.name, xml_reader.name_len) == 0) {
          depth = level;
          break;
        }
      }
    }
  }

  return tree->len > 0;
}

int daw_dp_is(const NODE *node, const char *name) {
  size_t len = strlen(name);
  return node->name_len == len && memcmp(node->name, name, len) == 0;
}

/* attribute `key`'s value as written, or NULL */
const char *daw_dp_attr_raw(const NODE *node, const char *key, size_t *len) {
  CTUI_XML xml_reader = {.type = CTUI_XML_OPEN,
                         .name = node->name,
                         .name_len = node->name_len,
                         .attrs = node->attrs,
                         .attrs_len = node->attrs_len};
  const char *value;
  return ctui_xml_attr(&xml_reader, key, &value, len) ? value : NULL;
}

/* attribute `key` decoded into out ("" if none); 1 if there was one */
int daw_dp_attr_str(const NODE *node, const char *key, char *out, size_t cap) {
  size_t len;
  const char *value = daw_dp_attr_raw(node, key, &len);

  out[0] = '\0';
  if (!value) {
    return 0;
  }

  CTUI_BUF buf = {0};
  ctui_xml_unescape(value, len, NULL, &buf);
  snprintf(out, cap, "%s", buf.s ? buf.s : "");
  free(buf.s);

  return 1;
}

int daw_dp_attr_is(const NODE *node, const char *key, const char *want) {
  char value[64];
  return daw_dp_attr_str(node, key, value, sizeof value) &&
         strcmp(value, want) == 0;
}

/* attribute `key` as a number, def if none or not one (nor finite) */
double daw_dp_attr_num(const NODE *node, const char *key, double def) {
  char value[64];
  char *end;

  if (!daw_dp_attr_str(node, key, value, sizeof value)) {
    return def;
  }

  double d = strtod(value, &end);
  return end != value && isfinite(d) ? d : def;
}

int daw_dp_attr_bool(const NODE *node, const char *key, int def) {
  char value[16];
  if (!daw_dp_attr_str(node, key, value, sizeof value)) {
    return def;
  }

  return strcmp(value, "true") == 0 || strcmp(value, "True") == 0 ||
         strcmp(value, "1") == 0;
}

/* --- the import's state --------------------------------------------- */

int daw_dp_grow(void *arr, size_t *cap, size_t count, size_t elem) {
  if (count < *cap) {
    return 1;
  }

  size_t new_cap = *cap ? *cap * 2 : 8;
  void *g = realloc(*(void **)arr, new_cap * elem);

  if (!g) {
    return 0;
  }

  *(void **)arr = g;
  *cap = new_cap;
  return 1;
}

/* a line of the report; the same line again counts up */
void daw_dp_report(CTX *ctx, const char *fmt, ...) {
  char line[512];
  va_list args;

  va_start(args, fmt);
  vsnprintf(line, sizeof line, fmt, args);
  va_end(args);

  for (size_t i = 0; i < ctx->n_lines; i++) {
    if (strcmp(ctx->lines[i].text, line) == 0) {
      ctx->lines[i].n++;
      return;
    }
  }

  char *buf = malloc(strlen(line) + 1);
  if (!buf || !daw_dp_grow(&ctx->lines, &ctx->cap_lines, ctx->n_lines,
                           sizeof *ctx->lines)) {
    free(buf);
    ctx->failed = 1;
    return;
  }

  strcpy(buf, line);
  ctx->lines[ctx->n_lines++] = (REPORT_LINE){buf, 1};
}

const NODE *daw_dp_node(const CTX *ctx, int i) { return &ctx->t.n[i]; }

/* the first child named name, -1 none */
int daw_dp_child(const CTX *ctx, int parent, const char *name) {
  for (int i = ctx->t.n[parent].child; i >= 0; i = ctx->t.n[i].next) {
    if (daw_dp_is(&ctx->t.n[i], name)) {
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
int64_t daw_dp_secs(const CTX *ctx, double t) {
  const double lim = (double)TICK_LIMIT * 64;
  double f = t * ctx->p->rate;
  return !(f > -lim) ? -(int64_t)lim
         : f < lim   ? (int64_t)llround(f)
                     : (int64_t)lim;
}

int64_t daw_dp_frame_of(const CTX *ctx, int64_t tick) {
  return daw_tempo_map_frame(&ctx->p->tempo, tick);
}

int64_t daw_dp_tick_of(const CTX *ctx, int64_t frame) {
  return daw_tempo_map_tick(&ctx->p->tempo, frame);
}

/* content time t's tick */
int64_t daw_dp_at(const CTX *ctx, MAP map, double t) {
  if (!map.seconds) {
    return daw_dp_clamp_tick((double)map.tick + t * DAW_PPQN);
  }

  double f = (double)map.frame + t * ctx->p->rate;
  int64_t lim = daw_dp_frame_of(ctx, TICK_LIMIT);
  return daw_dp_tick_of(ctx, !(f > (double)-lim) ? -lim
                             : f > (double)lim   ? lim
                                                 : (int64_t)llround(f));
}

/* a timeline in seconds (or beats) whose content time t0 is at tick */
MAP daw_dp_map_at(const CTX *ctx, int seconds, int64_t tick, double t0) {
  MAP map = {seconds, 0, 0};
  if (seconds) {
    map.frame = daw_dp_frame_of(ctx, tick) - daw_dp_secs(ctx, t0);
  }

  else {
    map.tick = daw_dp_clamp_tick((double)tick - t0 * DAW_PPQN);
  }

  return map;
}

/* the unit node sets with attribute `key` ("timeUnit", "contentTimeUnit"),
 * else inherit (1 seconds, 0 beats) */
int daw_dp_unit(const NODE *node, const char *key, int inherit) {
  char value[16];
  if (!daw_dp_attr_str(node, key, value, sizeof value)) {
    return inherit;
  }

  return strcmp(value, "seconds") == 0 ? 1
         : strcmp(value, "beats") == 0 ? 0
                                       : inherit;
}

/* a timeline node in its own unit, its content time 0 where the parent's
 * is */
MAP daw_dp_map_unit(const CTX *ctx, const NODE *node, MAP parent) {
  int s = daw_dp_unit(node, "timeUnit", parent.seconds);
  return s == parent.seconds
             ? parent
             : daw_dp_map_at(ctx, s, daw_dp_at(ctx, parent, 0), 0);
}

/* frames over d seconds or beats from tick */
int64_t daw_dp_span_frames(const CTX *ctx, int seconds, int64_t tick,
                           double d) {
  if (d <= 0) {
    return 0;
  }

  if (seconds) {
    return daw_dp_secs(ctx, d);
  }

  return daw_dp_frame_of(ctx, daw_dp_clamp_tick((double)tick + d * DAW_PPQN)) -
         daw_dp_frame_of(ctx, tick);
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
static uint32_t bar_beats(CTX *ctx, double num, double den, uint32_t *unit) {
  *unit = 4;
  if (num == floor(num) && den == floor(den) && num >= 1 && num <= 64 &&
      den >= 1 && den <= 32 &&
      daw_tempo_meter_ok((uint32_t)num, (uint32_t)den)) {
    *unit = (uint32_t)den;
    return (uint32_t)num;
  }

  if (den <= 0) {
    daw_dp_report(ctx, "a time signature over %g: taken as /4", den);
    den = 4;
  }

  double q = num * 4 / den;
  if (!(q >= 1) || q > 64) {
    return 4;
  }

  uint32_t bar = (uint32_t)llround(q);
  if (fabs(q - bar) > 1e-6) {
    daw_dp_report(ctx,
                  "%g/%g: a bar of %u beats (the metronome counts quarters)",
                  num, den, bar);
  }

  return bar;
}

static int by_tick(const void *a, const void *b) {
  const TEMPO_EVENT *x = a;
  const TEMPO_EVENT *y = b;
  return x->tick < y->tick ? -1 : x->tick > y->tick;
}

static double bpm_value(const NODE *node) {
  double value = daw_dp_attr_num(node, "value", 120);
  return value >= 1 && value <= 999 ? value : 120;
}

static DAW_TEMPO rate_of(const CTX *ctx, double bpm) {
  return daw_tempo_bpm((uint32_t)llround(bpm * 1000), ctx->p->rate);
}

/* Transport and the arrangement's tempo / signature automation into the
 * project's tempo map (stepped) */
static void tempo(CTX *ctx, int project, int arrangement) {
  double bpm = 120;
  uint32_t beats = 4;
  uint32_t unit = 4;
  int tr = daw_dp_child(ctx, project, "Transport");

  if (tr >= 0) {
    int tempo_node = daw_dp_child(ctx, tr, "Tempo");
    if (tempo_node >= 0) {
      bpm = bpm_value(daw_dp_node(ctx, tempo_node));
    }

    int s = daw_dp_child(ctx, tr, "TimeSignature");
    if (s >= 0) {
      beats = bar_beats(
          ctx, daw_dp_attr_num(daw_dp_node(ctx, s), "numerator", 4),
          daw_dp_attr_num(daw_dp_node(ctx, s), "denominator", 4), &unit);
    }
  }

  if (!daw_tempo_map_set_meter(&ctx->p->tempo, 0, rate_of(ctx, bpm), beats,
                               unit)) {
    ctx->failed = 1;
  }

  if (arrangement < 0) {
    return;
  }

  TEMPO_EVENT *event = NULL;
  size_t count = 0;
  size_t cap = 0;
  const char *kinds[] = {"TempoAutomation", "TimeSignatureAutomation"};

  for (int k = 0; k < 2; k++) {
    int points_node = daw_dp_child(ctx, arrangement, kinds[k]);
    if (points_node < 0) {
      continue;
    }

    MAP map =
        daw_dp_map_unit(ctx, daw_dp_node(ctx, points_node), (MAP){0, 0, 0});
    FOR_CHILDREN(ctx, points_node, i) {
      const NODE *pt = daw_dp_node(ctx, i);
      TEMPO_EVENT incoming = {0, 0, 0, 0, 0};

      if (k == 0 && daw_dp_is(pt, "RealPoint")) {
        incoming.bpm = bpm_value(pt);
        incoming.ramp = daw_dp_attr_is(pt, "interpolation", "linear");
      }

      else if (k == 1 && daw_dp_is(pt, "TimeSignaturePoint")) {
        incoming.beats =
            bar_beats(ctx, daw_dp_attr_num(pt, "numerator", 4),
                      daw_dp_attr_num(pt, "denominator", 4), &incoming.unit);
      }

      else {
        continue;
      }

      incoming.tick = daw_dp_at(ctx, map, daw_dp_attr_num(pt, "time", 0));
      if (incoming.tick < 0) {
        continue;
      }

      if (!daw_dp_grow(&event, &cap, count, sizeof *event)) {
        ctx->failed = 1;
        free(event);
        return;
      }

      event[count++] = incoming;
    }
  }

  if (count > 1) {
    qsort(event, count, sizeof *event, by_tick);
  }

  /* a meter change inside a ramp is a point of it: the line's tempo
   * there, ramping on to the next tempo point */
  for (size_t i = 0, last = SIZE_MAX; i < count; i++) {
    if (event[i].bpm) {
      last = i;
      continue;
    }

    if (last == SIZE_MAX || !event[last].ramp) {
      continue;
    }

    size_t j = i + 1;
    while (j < count && !event[j].bpm) {
      j++;
    }

    if (j < count && event[j].tick > event[last].tick) {
      const double x = (double)(event[i].tick - event[last].tick) /
                       (double)(event[j].tick - event[last].tick);
      event[i].bpm = event[last].bpm + (event[j].bpm - event[last].bpm) * x;
      event[i].ramp = 1;
    }
  }

  for (size_t i = 0; i < count; i++) {
    bpm = event[i].bpm ? event[i].bpm : bpm;
    if (event[i].beats) {
      beats = event[i].beats;
      unit = event[i].unit;
    }

    if (!daw_tempo_map_set_meter(&ctx->p->tempo, event[i].tick,
                                 rate_of(ctx, bpm), beats, unit) ||
        (event[i].ramp &&
         !daw_tempo_map_set_ramp(&ctx->p->tempo, event[i].tick, 1))) {
      ctx->failed = 1;
    }
  }

  free(event);
}

void daw_dp_markers(CTX *ctx, int list, MAP parent) {
  MAP map = daw_dp_map_unit(ctx, daw_dp_node(ctx, list), parent);
  FOR_CHILDREN(ctx, list, i) {
    if (!daw_dp_is(daw_dp_node(ctx, i), "Marker")) {
      continue;
    }

    char name[256];
    daw_dp_attr_str(daw_dp_node(ctx, i), "name", name, sizeof name);
    int64_t tick =
        daw_dp_at(ctx, map, daw_dp_attr_num(daw_dp_node(ctx, i), "time", 0));

    if (tick >= 0 && !daw_marker_add(ctx->p, tick, name)) {
      ctx->failed = 1;
    }
  }
}

/* --- the whole ---------------------------------------------------------- */

/* a metadata.xml field's bytes at most (the rest cut) */
#define META_MAX 4096

int daw_dawproject_metadata(DAW_PROJECT *project, const char *xml, size_t len) {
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
  CTUI_XML xml_reader;
  ctui_xml_init(&xml_reader, xml, len);

  int idx = ctui_xml_next(&xml_reader);
  while (idx != CTUI_XML_END && idx != CTUI_XML_OPEN) {
    idx = ctui_xml_next(&xml_reader);
  }

  if (idx != CTUI_XML_OPEN || !ctui_xml_is(&xml_reader, "MetaData") ||
      xml_reader.self) {
    return 1;
  }

  while ((idx = ctui_xml_next(&xml_reader)) != CTUI_XML_END &&
         idx != CTUI_XML_CLOSE) {
    if (idx != CTUI_XML_OPEN) {
      continue;
    }

    size_t kind = 0;
    while (kind < n_tags && !ctui_xml_is(&xml_reader, TAGS[kind].tag)) {
      kind++;
    }

    if (kind == n_tags) {
      if (!xml_reader.self) {
        ctui_xml_skip(&xml_reader);
      }

      continue;
    }

    CTUI_BUF buf = {0};
    if (!xml_reader.self) {
      ctui_xml_content(&xml_reader, 0, &buf);
    }

    if (buf.len > META_MAX) {
      /* cut at a character's start */
      size_t cut = META_MAX;
      while (cut && ((unsigned char)buf.s[cut] & 0xc0) == 0x80) {
        cut--;
      }

      buf.s[cut] = '\0';
    }

    const int ok = daw_project_set_info(project, TAGS[kind].field, buf.s);
    free(buf.s);

    if (!ok) {
      return 0;
    }
  }

  return 1;
}

static char *report_text(const CTX *ctx) {
  CTUI_BUF buf = {0};
  for (size_t i = 0; i < ctx->n_lines; i++) {
    if (ctx->lines[i].n > 1) {
      ctui_buf_printf(&buf, "%s (%ux)\n", ctx->lines[i].text, ctx->lines[i].n);
    }

    else {
      ctui_buf_printf(&buf, "%s\n", ctx->lines[i].text);
    }
  }

  if (!buf.s) {
    ctui_buf_add(&buf, "", 0);
  }

  return buf.s;
}

static void ctx_free(CTX *ctx) {
  free(ctx->t.n);
  for (size_t i = 0; i < ctx->n_lines; i++) {
    free(ctx->lines[i].text);
  }

  free(ctx->lines);
  for (size_t i = 0; i < ctx->n_ids; i++) {
    free(ctx->ids[i].xml_id);
  }

  free(ctx->ids);
  free(ctx->senders);

  for (size_t i = 0; i < ctx->n_params; i++) {
    free(ctx->params[i].xml_id);
  }

  free(ctx->params);
}

static void overlaps(CTX *ctx) {
  for (size_t i = 0; i < ctx->p->n_tracks; i++) {
    DAW_TRACK *track = ctx->p->tracks[i];
    if (track->n_clips > 1) {
      qsort(track->clips, track->n_clips, sizeof *track->clips,
            daw_dp_clip_cmp);
    }

    for (size_t k = 1; k < track->n_clips; k++) {
      const DAW_CLIP *clip = track->clips[k - 1];
      if (clip->start + clip->length > track->clips[k]->start) {
        daw_dp_report(ctx,
                      "%s: overlapping clips (from several lanes): kept as "
                      "they are",
                      track->name);
        break;
      }
    }
  }
}

DAW_PROJECT *daw_dawproject_parse(const char *xml, size_t len, uint32_t rate,
                                  const DAW_DP_FILES *files, char **report_out,
                                  char *err, size_t errlen) {
  CTX ctx = {.files = files};
  *report_out = NULL;

  if (!tree_build(&ctx.t, xml, len)) {
    snprintf(err, errlen, "%s",
             ctx.t.len ? "out of memory, or too big" : "no XML in it");
    ctx_free(&ctx);
    return NULL;
  }

  if (!daw_dp_is(&ctx.t.n[0], "Project")) {
    snprintf(err, errlen, "not a DAWproject (its root isn't <Project>)");
    ctx_free(&ctx);
    return NULL;
  }

  ctx.p = daw_project_new(rate);
  if (!ctx.p) {
    snprintf(err, errlen, "out of memory");
    ctx_free(&ctx);
    return NULL;
  }

  int arr = daw_dp_child(&ctx, 0, "Arrangement");
  tempo(&ctx, 0, arr);
  int status = daw_dp_child(&ctx, 0, "Structure");
  int master = 0;

  if (status >= 0) {
    FOR_CHILDREN(&ctx, status, i) {
      if (daw_dp_is(daw_dp_node(&ctx, i), "Track")) {
        daw_dp_track(&ctx, i, -1, &master);
      }
    }
  }

  daw_dp_sends(&ctx);
  if (arr >= 0) {
    FOR_CHILDREN(&ctx, arr, i) {
      if (daw_dp_is(daw_dp_node(&ctx, i), "Lanes")) {
        daw_dp_lanes(&ctx, i, NULL, (MAP){0, 0, 0});
      }

      else if (daw_dp_is(daw_dp_node(&ctx, i), "Markers")) {
        daw_dp_markers(&ctx, i, (MAP){0, 0, 0});
      }
    }
  }

  int scenes = daw_dp_child(&ctx, 0, "Scenes");
  if (scenes >= 0 && ctx.t.n[scenes].child >= 0) {
    daw_dp_report(&ctx, "scenes (the session view): not imported");
  }

  overlaps(&ctx);
  if (ctx.end > ctx.p->length) {
    ctx.p->length = ctx.end;
  }

  char *text = ctx.failed ? NULL : report_text(&ctx);
  ctx_free(&ctx);

  if (!text) {
    snprintf(err, errlen, "out of memory");
    daw_project_free(ctx.p);
    return NULL;
  }

  *report_out = text;
  return ctx.p;
}
