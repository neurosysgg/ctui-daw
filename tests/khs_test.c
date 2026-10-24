/* Kilohearts' plugin states (import/khs.h; ctui-wm's notes/vst-replace.md
 * v2): states made here -- a u32 1, a u32 length, a zip (stored or
 * deflated) holding state.json -- read; their values as Kilohearts
 * writes them (strings) and as JSON's own; the module table; a Snap Heap's
 * lanes and snap-ins, a Multipass nested in it through its proxy, one
 * broken; every way a state can be wrong; every truncation of one read
 * without a fault. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/control.h"
#include "engine/model.h"
#include "engine/updown.h"
#include "import/khs.h"
#include "import/khs_build.h"
#include "import/zip.h"
#include "zip_write.h"

static char dir[] = "/tmp/daw-khs-XXXXXX";

/* a component state: 1, the zip's length, a zip of members m (n of
 * them); malloc'd, *len long */
static uint8_t *state_of(const MEMBER *m, size_t n, size_t *len) {
  char path[600];
  snprintf(path, sizeof path, "%s/state.zip", dir);
  if (!zip_write(path, m, n, 0, "")) {
    return NULL;
  }
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  const long z = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
  uint8_t *out =
      z > 0 && fseek(f, 0, SEEK_SET) == 0 ? malloc((size_t)z + 8) : NULL;
  const size_t got = out ? fread(out + 8, 1, (size_t)z, f) : 0;
  fclose(f);
  if (!out || got != (size_t)z) {
    free(out);
    return NULL;
  }
  const uint32_t v[2] = {1, (uint32_t)z};
  for (int k = 0; k < 8; k++) {
    out[k] = (uint8_t)(v[k / 4] >> (8 * (k % 4)));
  }
  *len = (size_t)z + 8;
  return out;
}

/* a state of one state.json holding json */
static uint8_t *json_state(const char *json, int deflate, size_t *len) {
  const MEMBER m = {"state.json", (const unsigned char *)json, strlen(json),
                    deflate};
  return state_of(&m, 1, len);
}

static const char LIMITER[] =
    "{\"meta\": {\"author\": \"me\"}, \"version\": {\"format\": \"1\"},"
    " \"preset\": {\"name\": \"\"}, \"model\": {\"pre_gain\": \"1.5\","
    " \"$type\": \"limiter\", \"post_gain\": 0.25, \"threshold\": \"abc\","
    " \"release\": \"1e999\", \"blank\": \"\", \"tail\": \"2x\","
    " \"on\": \"true\", \"off\": false, \"odd\": \"yes\","
    " \"defaults\": {\"enabled\": \"false\"}}}";

static void test_values(void) {
  for (int deflate = 0; deflate < 2; deflate++) {
    size_t n = 0;
    uint8_t *s = json_state(LIMITER, deflate, &n);
    DAW_KHS k;
    char err[256] = "";
    const int ok = s && daw_khs_read(&k, s, n, err, sizeof err);
    DAW_TEST_ASSERT(ok && !strcmp(k.type, "limiter"),
                    "a %s state read, its model's type",
                    deflate ? "deflated" : "stored");
    if (!ok) {
      free(s);
      continue;
    }
    const CTUI_JSON *m = k.model;
    DAW_TEST_ASSERT(daw_khs_num(m, "pre_gain", 0) == 1.5 &&
                        daw_khs_num(m, "post_gain", 0) == 0.25,
                    "numbers as strings and as JSON's");
    DAW_TEST_ASSERT(daw_khs_num(m, "threshold", -1) == -1 &&
                        daw_khs_num(m, "release", -1) == -1 &&
                        daw_khs_num(m, "blank", -1) == -1 &&
                        daw_khs_num(m, "tail", -1) == -1 &&
                        daw_khs_num(m, "missing", -1) == -1 &&
                        daw_khs_num(m, "defaults", -1) == -1,
                    "not a number, infinite, empty, trailing junk, missing, "
                    "an object: the fallback");
    DAW_TEST_ASSERT(daw_khs_bool(m, "on", 0) == 1 &&
                        daw_khs_bool(m, "off", 1) == 0 &&
                        daw_khs_bool(m, "odd", 7) == 7 &&
                        daw_khs_bool(m, "pre_gain", 7) == 7,
                    "switches: \"true\", JSON's false, else the fallback");
    DAW_TEST_ASSERT(!strcmp(daw_khs_str(m, "tail", ""), "2x") &&
                        !strcmp(daw_khs_str(m, "post_gain", "-"), "-"),
                    "words: a string, else the fallback");
    DAW_TEST_ASSERT(!daw_khs_enabled(m) &&
                        daw_khs_enabled(ctui_json_get(m, "meta")),
                    "the module's on switch: its defaults' enabled, on when "
                    "not said");
    daw_khs_free(&k);
    free(s);
  }
}

static void test_modules(void) {
  const DAW_KHS_MODULE *d = daw_khs_module("disperser"),
                       *mp = daw_khs_module("multipass"),
                       *sh = daw_khs_module("micropass"),
                       *pp = daw_khs_module("phase_plant"),
                       *en = daw_khs_module("unison");
  DAW_TEST_ASSERT(
      d && !strcmp(d->name, "Disperser") && d->kind == DAW_KHS_EFFECT && mp &&
          mp->kind == DAW_KHS_CONTAINER && sh &&
          !strcmp(sh->name, "Snap Heap") && sh->kind == DAW_KHS_CONTAINER &&
          pp && pp->kind == DAW_KHS_INSTRUMENT && en &&
          !strcmp(en->name, "Ensemble"),
      "the modules by their models' types: effects, containers, "
      "an instrument, a product named apart from its type");
  DAW_TEST_ASSERT(!daw_khs_module("nonesuch") && !daw_khs_module("") &&
                      !daw_khs_module(NULL),
                  "an unknown type: none");
}

/* a Snap Heap: lane 1 a Disperser, then a Multipass nested (its proxy
 * beside) holding a Limiter; lane 2 empty; lane 3 a snap-in without a
 * state and one whose proxy has no main */
static const char HEAP[] =
    "{\"model\": {\"$type\": \"micropass\", \"lanes\": ["
    " {\"gain\": \"0.5\", \"snapins\": {\"$type\": \"snapin_list\","
    "  \"snapins\": ["
    "   {\"type_id\": \"kdsp\", \"state\": {\"model\": {\"$type\":"
    "    \"disperser\", \"order\": \"14\"}}},"
    "   {\"type_id\": \"kmup\", \"state\": {"
    "    \"proxy\": {\"model\": {\"$type\": \"host_proxy\", \"mix\": "
    "\"0.75\"}},"
    "    \"main\": {\"model\": {\"$type\": \"multipass\", \"lanes\": ["
    "     {\"snapins\": {\"snapins\": [{\"state\": {\"model\":"
    "      {\"$type\": \"limiter\"}}}]}}]}}}}]}},"
    " {\"snapins\": {\"snapins\": []}},"
    " {\"snapins\": {\"snapins\": [{\"type_id\": \"kzzz\"},"
    "  {\"state\": {\"proxy\": {\"model\": {\"mix\": \"1\"}}}}]}}]}}";

static void test_lanes(void) {
  size_t n = 0;
  uint8_t *s = json_state(HEAP, 1, &n);
  DAW_KHS k;
  char err[256] = "";
  const int ok = s && daw_khs_read(&k, s, n, err, sizeof err);
  DAW_TEST_ASSERT(ok && !strcmp(k.type, "micropass") &&
                      daw_khs_lanes(k.model) == 3 && !daw_khs_lane(k.model, 3),
                  "a Snap Heap: its three lanes, none past them");
  if (!ok) {
    free(s);
    return;
  }
  const CTUI_JSON *l1 = daw_khs_lane(k.model, 0), *proxy = NULL;
  const CTUI_JSON *a = daw_khs_snapin(l1, 0, &proxy);
  DAW_TEST_ASSERT(daw_khs_num(l1, "gain", 0) == 0.5 &&
                      daw_khs_snapins(l1) == 2 && a && !proxy &&
                      !strcmp(daw_khs_str(a, "$type", ""), "disperser") &&
                      daw_khs_num(a, "order", 0) == 14,
                  "a lane's gain, a snap-in's model and value");
  const CTUI_JSON *mp = daw_khs_snapin(l1, 1, &proxy);
  const CTUI_JSON *inner =
      mp ? daw_khs_snapin(daw_khs_lane(mp, 0), 0, &(const CTUI_JSON *){0})
         : NULL;
  DAW_TEST_ASSERT(
      mp && !strcmp(daw_khs_str(mp, "$type", ""), "multipass") && proxy &&
          daw_khs_num(proxy, "mix", 0) == 0.75 && inner &&
          !strcmp(daw_khs_str(inner, "$type", ""), "limiter"),
      "a Multipass nested: its model as main's, its proxy's mix, its own "
      "lanes' snap-ins");
  DAW_TEST_ASSERT(!daw_khs_snapin(l1, 2, &proxy) && !proxy &&
                      daw_khs_snapins(daw_khs_lane(k.model, 1)) == 0,
                  "none past a lane's snap-ins; an empty lane");
  const CTUI_JSON *l3 = daw_khs_lane(k.model, 2);
  proxy = l3;
  DAW_TEST_ASSERT(daw_khs_snapins(l3) == 2 && !daw_khs_snapin(l3, 0, &proxy) &&
                      !proxy && !daw_khs_snapin(l3, 1, &proxy) && !proxy,
                  "a snap-in without a state, a proxy without its main: "
                  "none (no proxy)");
  DAW_TEST_ASSERT(daw_khs_lanes(a) == 0 && !daw_khs_lane(NULL, 0) &&
                      daw_khs_snapins(NULL) == 0,
                  "no lanes in an effect, none of NULL");
  daw_khs_free(&k);
  free(s);
}

/* the read of n bytes at s fails, its reason holding want */
static void refused(const uint8_t *s, size_t n, const char *want,
                    const char *what) {
  DAW_KHS k;
  char err[256] = "";
  const int ok = daw_khs_read(&k, s, n, err, sizeof err);
  if (ok) {
    daw_khs_free(&k);
  }
  DAW_TEST_ASSERT(!ok && strstr(err, want) && !k.root, "%s (\"%s\")", what,
                  err);
}

static void test_refused(void) {
  static const uint8_t two[] = {2, 0, 0, 0, 4, 0, 0, 0, 'P', 'K', 3, 4};
  refused(two, sizeof two, "not a Kilohearts", "a state of version 2");
  refused(two, 7, "not a Kilohearts", "shorter than its header");
  static const uint8_t past[] = {1, 0, 0, 0, 9, 0, 0, 0, 'P', 'K', 3, 4};
  refused(past, sizeof past, "cut short", "a length past the end");
  static const uint8_t older[] = {1, 0, 0, 0, 4, 0, 0, 0, 0x11, 8, 0, 0};
  refused(older, sizeof older, "older", "the older binary state");
  static const uint8_t pk[] = {1, 0, 0, 0, 4, 0, 0, 0, 'P', 'K', 3, 4};
  refused(pk, sizeof pk, "not a zip", "\"PK\" and no zip");
  size_t n = 0;
  const MEMBER other = {"other.json", (const unsigned char *)"{}", 2, 0};
  uint8_t *s = state_of(&other, 1, &n);
  refused(s, n, "no state.json", "a zip without state.json");
  free(s);
  static const char *const bad[][2] = {
      {"{\"model\": ", "state.json"},
      {"{\"meta\": {}}", "no model"},
      {"{\"model\": \"limiter\"}", "no model"},
      {"[1, 2]", "no model"},
  };
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    s = json_state(bad[i][0], 0, &n);
    static const char *const what[] = {"broken JSON", "no model",
                                       "a model not an object",
                                       "an array, not an object"};
    refused(s, n, bad[i][1], what[i]);
    free(s);
  }
  static const char nul[] = "{\"model\": {}}\0junk";
  const MEMBER m = {"state.json", (const unsigned char *)nul, sizeof nul - 1,
                    1};
  s = state_of(&m, 1, &n);
  refused(s, n, "NUL", "a NUL inside state.json");
  free(s);
  /* a model without a type reads, its type "" */
  s = json_state("{\"model\": {\"x\": \"1\"}}", 0, &n);
  DAW_KHS k;
  char err[256];
  const int ok = s && daw_khs_read(&k, s, n, err, sizeof err);
  DAW_TEST_ASSERT(ok && !strcmp(k.type, "") && !daw_khs_module(k.type),
                  "a model without a type: read, its type \"\", no module");
  if (ok) {
    daw_khs_free(&k);
  }
  free(s);
}

/* every truncation of a state, and every one of its bytes flipped, read
 * without a fault (under SAN=1: without a bad read) */
static void test_truncated(void) {
  size_t n = 0;
  uint8_t *s = json_state(HEAP, 1, &n);
  if (!s) {
    DAW_TEST_ASSERT(0, "a state made");
    return;
  }
  size_t read = 0;
  for (size_t len = 0; len <= n; len++) {
    uint8_t *c = malloc(len ? len : 1);
    memcpy(c, s, len);
    DAW_KHS k;
    char err[256];
    if (daw_khs_read(&k, c, len, err, sizeof err)) {
      read++;
      daw_khs_free(&k);
    }
    free(c);
  }
  for (size_t at = 0; at < n; at++) {
    s[at] ^= 0x5a;
    DAW_KHS k;
    char err[256];
    if (daw_khs_read(&k, s, n, err, sizeof err)) {
      daw_khs_free(&k);
    }
    s[at] ^= 0x5a;
  }
  DAW_TEST_ASSERT(read == 1, "only the whole state reads; every truncation "
                             "and flipped byte without a fault");
  free(s);
}

/* the zip in memory: one member, read from bytes */
static void test_zip_mem(void) {
  size_t n = 0;
  uint8_t *s = json_state("{\"model\": {}}", 1, &n);
  DAW_ZIP z;
  char err[256];
  const int ok = s && daw_zip_open_mem(&z, s + 8, n - 8, err, sizeof err);
  const DAW_ZIP_ENTRY *e = ok ? daw_zip_find(&z, "state.json") : NULL;
  size_t tn = 0;
  char *t = e ? daw_zip_read(&z, e, 1 << 20, &tn, err, sizeof err) : NULL;
  DAW_TEST_ASSERT(ok && z.fd == -1 && t && !strcmp(t, "{\"model\": {}}"),
                  "a zip opened from memory, its member read");
  free(t);
  if (ok) {
    daw_zip_close(&z);
  }
  DAW_TEST_ASSERT(s && !daw_zip_open_mem(&z, s + 8, 21, err, sizeof err) &&
                      !daw_zip_open_mem(&z, NULL, 0, err, sizeof err),
                  "too short, none: refused");
  free(s);
}

/* --- made ours (v3) ------------------------------------------------------ */

static char lines[4096];

static void collect(void *user, const char *line) {
  (void)user;
  const size_t n = strlen(lines);
  snprintf(lines + n, sizeof lines - n, "%s\n", line);
}

static float pv(const DAW_DEVICE *d, const char *name) {
  for (uint32_t i = 0; d && i < d->type->n_params; i++) {
    if (!strcmp(d->type->params[i].name, name)) {
      return d->params[i];
    }
  }
  return NAN;
}

static int near(double a, double b) { return fabs(a - b) < 1e-3; }

/* json's model built at the end of a fresh track's chain: the device
 * made (NULL none), *made what was said; the track's chain in *ch */
static DAW_PROJECT *proj;
static char made_buf[160];
static DAW_DEVICE *made_of(const char *json, DAW_CHAIN **ch,
                           const char **made) {
  daw_project_free(proj);
  proj = daw_project_new(48000);
  DAW_TRACK *t = proj ? daw_track_add(proj, "t", DAW_TRACK_AUDIO, -1) : NULL;
  DAW_KHS k;
  char err[256];
  lines[0] = '\0';
  *ch = t ? &t->chain : NULL;
  if (!t || !daw_khs_parse(&k, json, err, sizeof err)) {
    return NULL;
  }
  DAW_KHS_BUILD b = {.name = "Plug", .report = collect, .p = proj};
  DAW_DEVICE *d = daw_khs_build(&b, *ch, k.model);
  snprintf(made_buf, sizeof made_buf, "%s", b.made ? b.made : "");
  *made = made_buf;
  daw_khs_free(&k);
  return b.failed ? NULL : d;
}

/* rack's one chain's device i, NULL none */
static DAW_DEVICE *in_rack(const DAW_DEVICE *rack, size_t i) {
  const DAW_CHAIN *c =
      rack && daw_rack_inner_n(rack) == 1 ? daw_rack_inner(rack, 0) : NULL;
  return c && i < c->n_devices ? c->devices[i] : NULL;
}

static int is(const DAW_DEVICE *d, const char *id) {
  return d && !strcmp(d->type->id, id);
}

static void test_disperser(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of("{\"model\": {\"$type\": \"disperser\", \"order\": "
                          "\"17\", \"cutoff\": \"734.0818\", \"q\": "
                          "\"0.95241135\"}}",
                          &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.disperser") && ch->n_devices == 1 &&
                      pv(d, "amount") == 17 &&
                      near(pv(d, "frequency"), 734.0818) &&
                      near(pv(d, "pinch"), 0.95241135) &&
                      pv(d, "spread") == 0 && pv(d, "dry/wet") == 100 &&
                      !d->bypass && !strcmp(made, "our disperser") && !lines[0],
                  "Disperser: its order the stages, cutoff the frequency, q "
                  "the pinch, nothing reported");
  d = made_of("{\"model\": {\"$type\": \"disperser\", \"order\": \"500\", "
              "\"cutoff\": \"5\", \"q\": \"99\", \"defaults\": {\"enabled\": "
              "\"false\"}}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.disperser") && pv(d, "amount") == 128 &&
                      pv(d, "frequency") == 20 && pv(d, "pinch") == 20 &&
                      d->bypass,
                  "past our ranges: held to them; off: bypassed");
}

static void test_limiter(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of("{\"model\": {\"$type\": \"limiter\", \"pre_gain\": "
                          "\"1\", \"post_gain\": \"1\", \"threshold\": "
                          "\"1\", \"release\": \"0.023\"}}",
                          &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.limiter") && ch->n_devices == 1 &&
                      pv(d, "gain") == 0 && pv(d, "ceiling") == 0 &&
                      near(pv(d, "release"), 23) &&
                      !strcmp(made, "our limiter"),
                  "Limiter at unity: ours alone, a 0 dB ceiling, its "
                  "release in ms");
  /* lim(x * 2.6097, 0.93325) = 0.93325 * lim(x * 2.6097 / 0.93325, 1) */
  d = made_of("{\"model\": {\"$type\": \"limiter\", \"pre_gain\": "
              "\"2.6097436\", \"threshold\": \"0.93325436\", \"release\": "
              "\"0.0005\"}}",
              &ch, &made);
  const DAW_DEVICE *l = in_rack(d, 0), *u = in_rack(d, 1);
  DAW_TEST_ASSERT(
      is(d, DAW_EFFECT_RACK) && ch->n_devices == 1 && is(l, "daw.limiter") &&
          near(pv(l, "gain"), 20 * log10(2.6097436 / 0.93325436)) &&
          pv(l, "release") == 1 && is(u, "daw.utility") &&
          near(pv(u, "gain"), 20 * log10(0.93325436)) && !in_rack(d, 2) &&
          !strcmp(made, "our limiter, a Utility after it"),
      "a threshold under 0 dB: our gain pre / threshold, a "
      "Utility after at the threshold, in one rack; the "
      "release held to 1 ms");
  d = made_of("{\"model\": {\"$type\": \"limiter\", \"pre_gain\": "
              "\"0.4026\", \"threshold\": \"1.7782794\", \"post_gain\": "
              "\"0.44668362\"}}",
              &ch, &made);
  const DAW_DEVICE *u1 = in_rack(d, 0), *u2 = in_rack(d, 2);
  l = in_rack(d, 1);
  DAW_TEST_ASSERT(
      is(u1, "daw.utility") &&
          near(pv(u1, "gain"), 20 * log10(0.4026 / 1.7782794)) &&
          is(l, "daw.limiter") && pv(l, "gain") == 0 && is(u2, "daw.utility") &&
          near(pv(u2, "gain"), 20 * log10(1.7782794 * 0.44668362)) &&
          !strcmp(made, "our limiter between two Utilities"),
      "pre under the threshold: a Utility before (ours can't cut), "
      "threshold x post after");
  d = made_of("{\"model\": {\"$type\": \"limiter\", \"threshold\": \"0\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(!d && ch && ch->n_devices == 0 &&
                      strstr(lines, "out of range"),
                  "a threshold of 0: nothing made, reported");
}

static void test_distortion(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of("{\"model\": {\"$type\": \"distortion\", \"type\": "
                          "\"saturate\", \"drive\": \"10\", \"mix\": "
                          "\"0.5\", \"bias\": \"0\", \"spread\": \"0\", "
                          "\"dynamics\": \"0\", \"dc_filter\": \"true\"}}",
                          &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") && near(pv(d, "drive"), 20) &&
                      pv(d, "curve") == 0 && pv(d, "output") == 0 &&
                      near(pv(d, "dry/wet"), 50) && !lines[0] &&
                      !strcmp(made, "our saturator"),
                  "Distortion: saturate the soft curve, its drive in dB, its "
                  "mix; nothing reported");
  static const char *const types[][2] = {
      {"overdrive", "3"}, {"hardclip", "1"}, {"foldback", "2"}};
  for (int i = 0; i < 3; i++) {
    char json[200];
    snprintf(json, sizeof json,
             "{\"model\": {\"$type\": \"distortion\", \"type\": \"%s\"}}",
             types[i][0]);
    d = made_of(json, &ch, &made);
    DAW_TEST_ASSERT(is(d, "daw.saturator") &&
                        pv(d, "curve") == (float)atoi(types[i][1]),
                    "%s: curve %s", types[i][0], types[i][1]);
  }
  d = made_of("{\"model\": {\"$type\": \"distortion\", \"type\": \"sine\", "
              "\"drive\": \"0.5\", \"bias\": \"-1\", \"spread\": \"0.2\", "
              "\"dynamics\": \"1\", \"dc_filter\": \"false\"}}",
              &ch, &made);
  const DAW_DEVICE *u = in_rack(d, 0), *s = in_rack(d, 1);
  DAW_TEST_ASSERT(is(d, DAW_EFFECT_RACK) && is(u, "daw.utility") &&
                      near(pv(u, "gain"), 20 * log10(0.5)) &&
                      is(s, "daw.saturator") && pv(s, "drive") == 0 &&
                      pv(s, "curve") == 0 &&
                      !strcmp(made, "our saturator, a Utility before it"),
                  "a drive under 0 dB: a Utility before, our drive 0; an "
                  "unknown type the soft curve");
  static const char *const said[] = {"sine: the soft curve", "bias: left out",
                                     "spread: left out", "dynamics: left out",
                                     "DC filter off"};
  for (size_t i = 0; i < sizeof said / sizeof *said; i++) {
    DAW_TEST_ASSERT(strstr(lines, said[i]) != NULL, "reported: %s", said[i]);
  }
  d = made_of("{\"model\": {\"$type\": \"distortion\", \"drive\": \"1000\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") && pv(d, "drive") == 36 &&
                      strstr(lines, "held to our 36"),
                  "a drive past ours: held, reported");
  d = made_of("{\"model\": {\"$type\": \"phaser\"}}", &ch, &made);
  DAW_TEST_ASSERT(!d && ch && ch->n_devices == 0 && !lines[0],
                  "a module we've no device for: nothing made, nothing said");
  daw_project_free(proj);
  proj = NULL;
}

/* --- the Convolver (v3b) -------------------------------------------------- */

static char asked[600], kept_name[600];
static int asked_factory = -1;
static size_t kept_len;

/* an impulse: one second at 48 kHz (none for a path with "Missing") */
static DAW_SAMPLE *fake_impulse(void *files, DAW_PROJECT *p, const char *path,
                                int factory, char *err, size_t errlen) {
  (void)files;
  snprintf(asked, sizeof asked, "%s", path);
  asked_factory = factory;
  if (strstr(path, "Missing")) {
    snprintf(err, errlen, "no such file");
    return NULL;
  }
  float *x = calloc(48000, sizeof(float));
  x[0] = 1.0f;
  DAW_SAMPLE *smp = x ? daw_sample_add(p, path, x, 48000, 48000, 1) : NULL;
  if (smp) {
    smp->total = 48000;
  }
  return smp;
}

static char *fake_keep(void *files, const char *name, const void *data,
                       size_t len) {
  (void)files;
  (void)data;
  snprintf(kept_name, sizeof kept_name, "%s", name);
  kept_len = len;
  char *path = malloc(strlen(name) + 8);
  if (path) {
    sprintf(path, "/kept/%s", name);
  }
  return path;
}

/* state's model (n bytes: a component state; 0: json's text) built with
 * the hooks (or none) on a fresh track */
static DAW_DEVICE *conv_of(const uint8_t *state, size_t n, const char *json,
                           int hooks, DAW_CHAIN **ch) {
  daw_project_free(proj);
  proj = daw_project_new(48000);
  DAW_TRACK *t = proj ? daw_track_add(proj, "t", DAW_TRACK_AUDIO, -1) : NULL;
  DAW_KHS k;
  char err[256];
  lines[0] = asked[0] = kept_name[0] = '\0';
  asked_factory = -1;
  *ch = t ? &t->chain : NULL;
  const int ok = state ? daw_khs_read(&k, state, n, err, sizeof err)
                       : daw_khs_parse(&k, json, err, sizeof err);
  if (!t || !ok) {
    return NULL;
  }
  DAW_KHS_BUILD b = {.name = "Plug",
                     .report = collect,
                     .p = proj,
                     .state = &k,
                     .impulse = hooks ? fake_impulse : NULL,
                     .keep = hooks ? fake_keep : NULL};
  DAW_DEVICE *d = daw_khs_build(&b, *ch, k.model);
  daw_khs_free(&k);
  return b.failed ? NULL : d;
}

#define METALLIC                                                               \
  "\"sample\": {\"data\": {\"$type\": \"sample_reference\", \"path\": "        \
  "[\"factory\", \"Impulse Responses\", \"Spaces Artificial\", "               \
  "\"Metallic.flac\"]}}"

static void test_convolver(void) {
  DAW_CHAIN *ch;
  DAW_DEVICE *d = conv_of(
      NULL, 0,
      "{\"model\": {\"$type\": \"convolver\", \"tone\": \"-0.44\", \"mix\": "
      "\"0.5\", \"size\": \"0.5\", \"feedback\": \"0.744\", \"pre_delay\": "
      "{\"time\": \"0.0025\", \"sync_mode\": \"time\"}, \"trim_start\": "
      "\"0.1\", \"trim_end\": \"0.3\", \"fade_in\": \"0.5\", \"fade_out\": "
      "\"0.62\", \"reverse\": \"true\", " METALLIC "}}",
      1, &ch);
  const DAW_SAMPLE *smp = d ? d->data : NULL;
  DAW_TEST_ASSERT(
      is(d, "daw.convolver") && smp && asked_factory == 1 &&
          !strcmp(asked, "Impulse Responses/Spaces Artificial/Metallic.flac"),
      "the factory's impulse by its path under Kilohearts' content");
  /* heard: 20 % of 1 s, stretched to half: 100 ms; half of it faded in */
  DAW_TEST_ASSERT(
      d && near(pv(d, "start"), 10) && near(pv(d, "end"), 30) &&
          near(pv(d, "stretch"), 50) && near(pv(d, "attack"), 50) &&
          near(pv(d, "fade out"), 62) && near(pv(d, "feedback"), 74.4) &&
          near(pv(d, "predelay"), 2.5) && near(pv(d, "tone"), -44) &&
          near(pv(d, "dry/wet"), 50) && pv(d, "reverse") == 1,
      "its trims, size, fades (shares of what's heard), "
      "feedback, tone, pre-delay, mix, reverse");
  DAW_TEST_ASSERT(!strstr(lines, "tone"), "its tone not reported");
  d = conv_of(NULL, 0,
              "{\"model\": {\"$type\": \"convolver\", \"sample\": {\"data\": "
              "{\"path\": [\"factory\", \"Grains\", \"Missing.flac\"]}}}}",
              1, &ch);
  DAW_TEST_ASSERT(!d && ch && ch->n_devices == 0 &&
                      strstr(lines, "not found (factory/Grains/Missing.flac)"),
                  "an impulse not there: nothing made, the file named");
  d = conv_of(NULL, 0,
              "{\"model\": {\"$type\": \"convolver\", \"sample\": {\"data\": "
              "{\"path\": [\"factory\", \"..\", \"x.flac\"]}}}}",
              1, &ch);
  DAW_TEST_ASSERT(!d && asked_factory == -1 && strstr(lines, "unreadable"),
                  "a path climbing out: refused before the hook");
  d = conv_of(NULL, 0, "{\"model\": {\"$type\": \"convolver\", " METALLIC "}}",
              0, &ch);
  DAW_TEST_ASSERT(!d && ch && ch->n_devices == 0 && !lines[0],
                  "no hooks to read an impulse: nothing made, nothing said");
  d = conv_of(
      NULL, 0,
      "{\"model\": {\"$type\": \"convolver\", \"size\": \"0.1\", "
      "\"pre_delay\": {\"time\": \"1\", \"sync_mode\": \"sync\"}, " METALLIC
      "}}",
      1, &ch);
  DAW_TEST_ASSERT(
      d && near(pv(d, "stretch"), 25) && near(pv(d, "predelay"), 250) &&
          strstr(lines, "held to our 25") && strstr(lines, "held to our 250") &&
          strstr(lines, "synced"),
      "past our ranges held, a synced pre-delay: reported");
  /* its own sample: the member kept as a file, then read from there */
  static const char own[] =
      "{\"model\": {\"$type\": \"convolver\", \"sample\": {\"data\": "
      "{\"$type\": \"sample_reference\", \"resource\": {\"path\": "
      "\"sample.flac\"}}}}}";
  const MEMBER m[2] = {
      {"state.json", (const unsigned char *)own, sizeof own - 1, 1},
      {"sample.flac", (const unsigned char *)"fLaC1234", 8, 0}};
  size_t n = 0;
  uint8_t *st = state_of(m, 2, &n);
  d = st ? conv_of(st, n, NULL, 1, &ch) : NULL;
  DAW_TEST_ASSERT(is(d, "daw.convolver") &&
                      !strcmp(kept_name, "Plug sample.flac") && kept_len == 8 &&
                      asked_factory == 0 &&
                      !strcmp(asked, "/kept/Plug sample.flac"),
                  "its own sample: kept beside, read from there");
  free(st);
  d = conv_of(NULL, 0, own, 1, &ch);
  DAW_TEST_ASSERT(!d && strstr(lines, "own impulse (sample.flac)"),
                  "its own sample with no zip at hand: reported");
  daw_project_free(proj);
  proj = NULL;
}

/* --- the containers (v4a) ------------------------------------------------ */

/* a lane: gain, pan, mix, mute, enabled, its snap-ins (a JSON list's
 * insides) */
#define LANE(g, pan, mix, mute, on, ins)                                       \
  "{\"gain\": \"" g "\", \"pan\": \"" pan "\", \"mix\": \"" mix                \
  "\", \"mute\": \"" mute "\", \"solo\": \"false\", \"enabled\": \"" on        \
  "\", \"snapins\": {\"snapins\": [" ins "]}}"
#define PLAIN(ins) LANE("1", "0", "1", "false", "true", ins)
#define SNAP(model) "{\"type_id\": \"kxxx\", \"state\": {\"model\": " model "}}"
#define DISPERSER "{\"$type\": \"disperser\", \"order\": \"4\"}"
#define GAIN(g) "{\"$type\": \"gain\", \"gain\": \"" g "\"}"
#define REVERSER "{\"$type\": \"reverser\"}"

#define MULTIPASS                                                                                              \
  "{\"model\": {\"$type\": \"multipass\", \"split_1_frequency\": "                                             \
  "\"100\", \"split_2_frequency\": \"500\", \"split_3_frequency\": "                                           \
  "\"2000\", \"split_4_frequency\": \"8000\", \"master\": {\"gain\": "                                         \
  "\"1\", \"mix\": \"0.25\"}, \"lanes\": [" LANE("0.5", "0", "1", "false", "true", SNAP(DISPERSER)) ", " LANE( \
      "1", "0", "1", "true", "true",                                                                           \
      SNAP(                                                                                                    \
          DISPERSER)) ", " PLAIN(SNAP(REVERSER)) ", " PLAIN("") ", " PLAIN(SNAP(GAIN("2"))) ", " PLAIN(SNAP(GAIN("0.5"))) ", " PLAIN(SNAP("{\"$type\": \"limiter\"}")) "]}}"
#define SNAP_HEAP                                                                                                                                            \
  "{\"model\": {\"$type\": \"micropass\", \"routing_1\": \"true\", "                                                                                         \
  "\"routing_2\": \"false\", \"routing_3\": \"true\", \"routing_4\": "                                                                                       \
  "\"false\", \"routing_5\": \"false\", \"routing_6\": \"false\", "                                                                                          \
  "\"lanes\": [" LANE("0.5", "-0.5", "1", "false", "true", SNAP(DISPERSER)) ", " PLAIN("") ", " LANE(                                                        \
      "1", "0", "0.5", "false", "true",                                                                                                                      \
      SNAP(                                                                                                                                                  \
          "{\"$"                                                                                                                                             \
          "type\""                                                                                                                                           \
          ": "                                                                                                                                               \
          "\"dist"                                                                                                                                           \
          "ortion"                                                                                                                                           \
          "\"}")) ", " LANE("1", "0", "1", "false", "false",                                                                                                 \
                            SNAP(GAIN(                                                                                                                       \
                                "2"))) ", " LANE("2", "0", "1", "false",                                                                                     \
                                                 "true",                                                                                                     \
                                                 "") ", " LANE("1", "0", "1",                                                                                \
                                                               "false",                                                                                      \
                                                               "false",                                                                                      \
                                                               SNAP(                                                                                         \
                                                                   DISPERSER)) ", " PLAIN("{\"type_id\": \"kmup\", \"state\": {\"main\": {\"model\": "       \
                                                                                          "{\"$type\": \"multipass\", \"lanes\": [" PLAIN(                   \
                                                                                              SNAP(                                                          \
                                                                                                  DISPERSER)) "]}}, \"proxy\": {\"model\": {\"$type\": "     \
                                                                                                              "\"host_proxy\", \"mix\": \"0.3\", \"gain\": " \
                                                                                                              "\"1\"}}}}") "]}}"

/* the fuzzer's seeds (tools/fuzz/seeds/khs/): KHS_SEEDS=DIR writes them */
static void seeds(const char *to) {
  static const char *const json[] = {LIMITER, HEAP, MULTIPASS, SNAP_HEAP};
  static const char *const names[] = {"made-limiter", "made-heap",
                                      "made-multipass", "made-snap-heap"};
  for (int i = 0; i < 4; i++) {
    size_t n = 0;
    uint8_t *s = json_state(json[i], i, &n);
    char path[600];
    snprintf(path, sizeof path, "%s/%s.state", to, names[i]);
    FILE *o = s ? fopen(path, "wb") : NULL;
    if (o) {
      fwrite(s, 1, n, o);
      fclose(o);
    }
    free(s);
  }
}

/* chain c's device i, NULL none */
static DAW_DEVICE *dev(const DAW_CHAIN *c, size_t i) {
  return c && i < c->n_devices ? c->devices[i] : NULL;
}

/* rack r's chain i, NULL none */
static DAW_CHAIN *chain(const DAW_DEVICE *r, size_t i) {
  return r && i < r->n_chains ? r->chains[i] : NULL;
}

static int vol(const DAW_CHAIN *c, double v) {
  return c && fabs(c->mixer.volume - v) < 1e-5;
}

/* a Multipass: its pre lane (6), its five bands split where it says --
 * a band's gain its chain's, one muted its snap-ins bypassed, a Reverser
 * a placeholder holding its model --, its post lane (7); its master's mix
 * the rack's own dry / wet */
static void test_multipass(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(MULTIPASS, &ch, &made);
  const DAW_CHAIN *wet = chain(d, 0);
  const DAW_DEVICE *pre = dev(wet, 0), *bands = dev(wet, 1),
                   *post = dev(wet, 2);
  DAW_TEST_ASSERT(
      is(d, DAW_EFFECT_RACK) && ch->n_devices == 1 && d->n_chains == 1 &&
          vol(wet, 1) && d->params[DAW_RACK_MIX] == 25.0f &&
          d->params[DAW_RACK_GAIN] == 0.0f && is(pre, "daw.utility") &&
          near(pv(pre, "gain"), -6.0206) && is(post, "daw.limiter") &&
          wet->n_devices == 3,
      "a Multipass: our rack, its master's mix its dry / wet, "
      "lane 6 before the bands, lane 7 after");
  int splits = bands && bands->split == DAW_RACK_BANDS && bands->n_chains == 5;
  static const float at[] = {100, 500, 2000, 8000};
  for (int k = 0; splits && k < 4; k++) {
    splits = bands->params[DAW_RACK_SPLIT(k)] == at[k];
  }
  DAW_TEST_ASSERT(splits, "its five bands split at its four frequencies");
  const DAW_CHAIN *b1 = chain(bands, 0), *b2 = chain(bands, 1),
                  *b3 = chain(bands, 2), *b4 = chain(bands, 3);
  const DAW_DEVICE *ph = dev(b3, 0);
  const DAW_PLUGIN *pl = is(ph, "daw.missing") ? ph->data : NULL;
  DAW_TEST_ASSERT(
      vol(b1, 0.5) && is(dev(b1, 0), "daw.disperser") && !dev(b1, 0)->bypass &&
          vol(b2, 1) && dev(b2, 0) && dev(b2, 0)->bypass && pl &&
          !strcmp(pl->format, "kilohearts") && !strcmp(pl->id, "kxxx") &&
          !strcmp(pl->name, "Reverser") && b4->n_devices == 0,
      "a band's gain its chain's, a muted one's snap-ins "
      "bypassed, a Reverser a placeholder, an empty band empty");
  DAW_TEST_ASSERT(
      !strcmp(made, "our rack, its bands: 5 snap-ins ours, 1 placeholder") &&
          strstr(lines, "a Reverser inside: none of our devices for it yet"),
      "said: %s", made);
}

/* a Snap Heap: its lanes in series, routing_k linking lanes side by side;
 * a lane's gain and pan its chain's, its mix a rack's dry / wet, off its
 * chain muted; in series a lane at gain round a rack, one off passed
 * through (reported); a Multipass nested at its proxy's mix */
static void test_snap_heap(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(SNAP_HEAP, &ch, &made);
  const DAW_CHAIN *c = chain(d, 0);
  const DAW_DEVICE *p12 = dev(c, 0), *p34 = dev(c, 1), *l5 = dev(c, 2),
                   *l6 = dev(c, 3), *l7 = dev(c, 4);
  DAW_TEST_ASSERT(is(d, DAW_EFFECT_RACK) && d->n_chains == 1 && vol(c, 1) &&
                      c->n_devices == 5,
                  "a Snap Heap: our rack, its lanes in its one chain");
  const DAW_CHAIN *l1 = chain(p12, 0), *l2 = chain(p12, 1);
  DAW_TEST_ASSERT(is(p12, DAW_EFFECT_RACK) && p12->n_chains == 2 &&
                      vol(l1, 0.5) && fabsf(l1->mixer.pan + 0.5f) < 1e-6f &&
                      is(dev(l1, 0), "daw.disperser") && l2->n_devices == 0,
                  "lanes 1 and 2 linked: side by side, lane 1 at its gain "
                  "and pan, lane 2 empty (what came in)");
  const DAW_CHAIN *l3 = chain(p34, 0), *l4 = chain(p34, 1);
  const DAW_DEVICE *dw = dev(l3, 0);
  DAW_TEST_ASSERT(is(p34, DAW_EFFECT_RACK) && is(dw, DAW_EFFECT_RACK) &&
                      dw->n_chains == 1 && dw->params[DAW_RACK_MIX] == 50.0f &&
                      is(dev(chain(dw, 0), 0), "daw.saturator") &&
                      l4->mixer.mute && is(dev(l4, 0), "daw.utility"),
                  "lane 3's mix a rack's dry / wet, lane 4 off: muted");
  DAW_TEST_ASSERT(is(l5, DAW_EFFECT_RACK) && vol(chain(l5, 0), 1) &&
                      near(l5->params[DAW_RACK_GAIN], 6.0206) &&
                      is(l6, "daw.disperser") && l6->bypass &&
                      strstr(lines, "a lane off in series: passed through"),
                  "in series: lane 5's gain round a rack, lane 6 off passed "
                  "through and reported");
  /* the nested Multipass' own rack at its proxy's 30 % (its master the
   * same knob, mirrored: taken once) */
  const DAW_DEVICE *bands = dev(chain(l7, 0), 0);
  DAW_TEST_ASSERT(is(l7, DAW_EFFECT_RACK) && l7->n_chains == 1 &&
                      near(l7->params[DAW_RACK_MIX], 30) &&
                      is(bands, DAW_EFFECT_RACK) &&
                      is(dev(chain(bands, 0), 0), "daw.disperser"),
                  "a Multipass nested: at its proxy's mix, ours");
  DAW_TEST_ASSERT(!strcmp(made, "our rack, its lanes: 5 snap-ins ours"),
                  "said: %s", made);
}

/* a modulation: target module and path, its source macro, its amount */
#define MOD(module, path, k, amount)                                           \
  "{\"target\": {\"module\": \"" module "\", \"path\": {\"entries\": [" path   \
  "]}}, \"source\": {\"path\": {\"entries\": [\"macros\", \"" k                \
  "\", \"modulation_source\"]}}, \"amount\": \"" amount                        \
  "\", \"enabled\": \"true\"}"
#define MACRO(v, mode)                                                         \
  "{\"name\": \"M\", \"value\": \"" v "\", \"range_mode\": \"" mode "\"}"

/* a Snap Heap's macros onto ours: a unipolar one on a Distortion's mix
 * (0 + 1 at 0.5: 50 %), a bipolar one on a Gain (0 dB +-0.2 of a guessed
 * -36..+36 dB: at 0.25, -7.2 dB), an inverted one on a nested Multipass'
 * mix (at 0.25: 75 %), the first on the nested one's macro 2 (0.2 + 0.5
 * at 0.5); one on another modulation's depth and a modulator's route
 * reported, the empty slots past numModulations left */
static void test_macros(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      "{\"model\": {\"$type\": \"micropass\", \"macros\": [" MACRO(
          "0.5",
          "unip"
          "ola"
          "r") ", " MACRO("0.25",
                          "bipolar") ", " MACRO("0.25",
                                                "inverted") "], "
                                                            "\"modulators\": "
                                                            "[{\"type\": "
                                                            "\"lfo\"}], "
                                                            "\"globals\": "
                                                            "{\"numModulations"
                                                            "\": \"6\", "
                                                            "\"modulations\": "
                                                            "[" MOD("1", "\"mix\"", "0", "1") ", " MOD("2", "\"gain\"", "1", "0.2") ", " MOD("3", "\"mix\"", "2", "1") ", " MOD(
                                                                "3",
                                                                "\"macro_"
                                                                "modulation_"
                                                                "sources\", "
                                                                "\"1\", "
                                                                "\"macro_"
                                                                "value\"",
                                                                "0",
                                                                "0.5") ", "
                                                                       "{\"targ"
                                                                       "et\": "
                                                                       "{\"modu"
                                                                       "le\": "
                                                                       "\"modul"
                                                                       "ation\""
                                                                       ", "
                                                                       "\"index"
                                                                       "\": "
                                                                       "\"0\"},"
                                                                       " "
                                                                       "\"sourc"
                                                                       "e\": "
                                                                       "{\"path"
                                                                       "\": "
                                                                       "{\"entr"
                                                                       "ies\": "
                                                                       "[\"macr"
                                                                       "os\", "
                                                                       "\"1\"]}"
                                                                       "}, "
                                                                       "\"amoun"
                                                                       "t\": "
                                                                       "\"1\"},"
                                                                       " "
                                                                       "{\"targ"
                                                                       "et\": "
                                                                       "{\"modu"
                                                                       "le\": "
                                                                       "\"2\", "
                                                                       "\"path"
                                                                       "\": "
                                                                       "{\"entr"
                                                                       "ies\": "
                                                                       "[\"gain"
                                                                       "\"]}}, "
                                                                       "\"sourc"
                                                                       "e\": "
                                                                       "{\"path"
                                                                       "\": "
                                                                       "{\"entr"
                                                                       "ies\": "
                                                                       "[\"modu"
                                                                       "lators"
                                                                       "\", "
                                                                       "\"0\"]}"
                                                                       "}, "
                                                                       "\"amoun"
                                                                       "t\": "
                                                                       "\"1\"},"
                                                                       " " MOD(
                                                                           "1",
                                                                           "\"m"
                                                                           "ix"
                                                                           "\"",
                                                                           "1",
                                                                           "1") "]}, "
                                                                                "\"lanes\": "
                                                                                "[" PLAIN(
                                                                                    "{\"type_"
                                                                                    "id\": "
                                                                                    "\"kdis\", "
                                                                                    "\"instance"
                                                                                    "_id\": "
                                                                                    "\"1\", "
                                                                                    "\"state\":"
                                                                                    " "
                                                                                    "{\"model\""
                                                                                    ": "
                                                                                    "{\"$"
                                                                                    "type\": "
                                                                                    "\"distorti"
                                                                                    "on\", "
                                                                                    "\"mix\": "
                                                                                    "\"0\"}}}, "
                                                                                    "{\"type_"
                                                                                    "id\": "
                                                                                    "\"kgai\", "
                                                                                    "\"instance"
                                                                                    "_id\": "
                                                                                    "\"2\", "
                                                                                    "\"state\":"
                                                                                    " "
                                                                                    "{\"model\""
                                                                                    ": " GAIN(
                                                                                        "1") "}"
                                                                                             "}"
                                                                                             ","
                                                                                             " "
                                                                                             "{"
                                                                                             "\"type_id\": \"kmup\", "
                                                                                             "\"instance_id\": \"3\", \"state\": {\"main\": {\"model\": "
                                                                                             "{"
                                                                                             "\"$type\": \"multipass\", \"lanes\": []}}, \"proxy\": "
                                                                                             "{"
                                                                                             "\"model\": {\"mix\": \"0\", \"gain\": \"1\", "
                                                                                             "\"macro_modulation_sources\": [{\"macro_value\": \"0\"}, "
                                                                                             "{"
                                                                                             "\"macro_value\": \"0.2\"}]}}}}") "]}}",
      &ch, &made);
  const DAW_CHAIN *c = chain(d, 0);
  const DAW_DEVICE *sat = dev(c, 0), *gain = dev(c, 1), *inner = dev(c, 2);
  DAW_TEST_ASSERT(is(sat, "daw.saturator") && near(pv(sat, "dry/wet"), 50) &&
                      d->params[DAW_RACK_MACRO(0)] == 63.5f,
                  "a unipolar macro on a Distortion's mix: 50 %% at 0.5 "
                  "(%g)",
                  sat ? (double)pv(sat, "dry/wet") : -1.0);
  DAW_TEST_ASSERT(is(gain, "daw.utility") && near(pv(gain, "gain"), -7.2),
                  "a bipolar one on a Gain: -7.2 dB at 0.25 (%g)",
                  gain ? (double)pv(gain, "gain") : -1.0);
  DAW_TEST_ASSERT(is(inner, DAW_EFFECT_RACK) &&
                      near(inner->params[DAW_RACK_MIX], 75) &&
                      near(inner->params[DAW_RACK_MACRO(1)], 0.45 * 127),
                  "an inverted one on a nested Multipass' mix: 75 %% at "
                  "0.25 (%g); the first on its macro 2 (%g)",
                  inner ? (double)inner->params[DAW_RACK_MIX] : -1.0,
                  inner ? (double)inner->params[DAW_RACK_MACRO(1)] : -1.0);
  DAW_TEST_ASSERT(
      strstr(lines, "a macro on another modulation's depth: left out") &&
          strstr(lines, "a modulator's (lfo) route: left out") &&
          !strstr(lines, "a second macro"),
      "a macro on another modulation's depth and a modulator's route "
      "reported; the slot past numModulations left");
}

/* a Dynamics: its slopes as our ratios (1 / s; under 1 below an
 * expansion; 0 infinity), the rest in its units, what's past ours held
 * and reported */
static void test_dynamics(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      "{\"model\": {\"$type\": \"dynamics\", \"in_gain\": \"0.72\", "
      "\"out_gain\": \"-5\", \"low_threshold\": \"-45\", \"low_ratio\": "
      "\"0.1\", \"high_threshold\": \"-34.5\", \"high_ratio\": "
      "\"0.033333335\", \"knee\": \"2.5\", \"attack\": \"0.2\", "
      "\"release\": \"3.11\", \"mix\": \"0.5\"}}",
      &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.dynamics") && near(pv(d, "in gain"), 0.72) &&
          near(pv(d, "out gain"), -5) && near(pv(d, "low threshold"), -45) &&
          near(pv(d, "low ratio"), 10) &&
          near(pv(d, "high threshold"), -34.5) &&
          fabs(pv(d, "high ratio") - 30) < 1e-3 && near(pv(d, "knee"), 2.5) &&
          near(pv(d, "attack"), 0.2) && near(pv(d, "release"), 3.11) &&
          near(pv(d, "mix"), 50) && !strcmp(made, "our Dynamics"),
      "a Dynamics ours: 10:1 upward below, 30:1 above (%g, %g)",
      d ? (double)pv(d, "low ratio") : -1.0,
      d ? (double)pv(d, "high ratio") : -1.0);
  d = made_of("{\"model\": {\"$type\": \"dynamics\", \"low_ratio\": \"20\", "
              "\"high_ratio\": \"0\", \"in_gain\": \"30\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.dynamics") && near(pv(d, "low ratio"), 0.05) &&
          pv(d, "high ratio") == DAW_UPDOWN_RATIO_MAX &&
          near(pv(d, "in gain"), 24) &&
          strstr(lines, "a Dynamics' in gain of 30 dB: held to our -24 .. 24"),
      "slope 20 below: 1:20; 0 above: infinity; +30 dB in held, reported");
}

/* a Dynamics' knobs under a container's macros: an inverted one at 1 on
 * its high ratio (Comp: 1:1 at 0, its own 28.7:1 at 1), a unipolar one
 * at 0 on its attack (its 0.2 ms to the knob's top), one at 0.5 on its
 * low ratio (1:1 to infinity: half way along ours, 10:1) */
static void test_dynamics_macros(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      "{\"model\": {\"$type\": \"micropass\", \"macros\": [{\"value\": "
      "\"1\", \"range_mode\": \"inverted\"}, {\"value\": \"0\"}, "
      "{\"value\": \"0.5\"}], \"globals\": {\"numModulations\": \"3\", "
      "\"modulations\": [" MOD(
          "1", "\"high_ratio\"", "0",
          "-0.8124608") ", " MOD("1", "\"attack\"", "1",
                                 "1") ", " MOD("1",
                                               "\"low_"
                                               "ratio\"",
                                               "2",
                                               "0.5") "]}"
                                                      ", "
                                                      "\"l"
                                                      "an"
                                                      "es"
                                                      "\":"
                                                      " [" PLAIN(
                                                          "{\"instance_id\": "
                                                          "\"1\", \"state\": "
                                                          "{\"model\": "
                                                          "{\"$type\": "
                                                          "\"dynamics\", "
                                                          "\"high_ratio\": "
                                                          "\"0.034856144\", "
                                                          "\"attack\": "
                                                          "\"0.2\", "
                                                          "\"low_ratio\": "
                                                          "\"1\"}}}") "]}}",
      &ch, &made);
  const DAW_DEVICE *dy = dev(chain(d, 0), 0);
  DAW_DEVICE *rack = NULL;
  const int hr = dy ? daw_param_index(dy->type, "high ratio") : -1;
  const DAW_MACRO_MAP *m =
      hr >= 0 ? daw_macro_of(proj, dy->id, (uint32_t)hr, &rack) : NULL;
  DAW_TEST_ASSERT(is(dy, "daw.dynamics") && m && rack == d &&
                      fabs(m->min - 1.00168) < 1e-3 &&
                      fabs(m->max - 1 / 0.034856144) < 1e-2 &&
                      fabs(pv(dy, "high ratio") - 1 / 0.034856144) < 1e-2,
                  "Comp on the high ratio: %g .. %g, at 1 %g", m ? m->min : -1,
                  m ? m->max : -1, dy ? (double)pv(dy, "high ratio") : -1.0);
  const int at = dy ? daw_param_index(dy->type, "attack") : -1;
  m = at >= 0 ? daw_macro_of(proj, dy->id, (uint32_t)at, &rack) : NULL;
  DAW_TEST_ASSERT(m && near(m->min, 0.2) && near(m->max, 1000) &&
                      near(pv(dy, "attack"), 0.2),
                  "the attack: 0.2 .. 1000 ms, at 0 its 0.2");
  DAW_TEST_ASSERT(fabs(pv(dy, "low ratio") - 10) < 1e-2,
                  "the low ratio half way to infinity: %g",
                  dy ? (double)pv(dy, "low ratio") : -1.0);
}

/* containers nested past the cap: the rest placeholders, reported (as
 * deep as ctui's JSON reads) */
static void test_nested(void) {
  char json[8192] = "";
  const int deep = 9;
  for (int i = 0; i < deep; i++) {
    strcat(json, i ? "{\"type_id\": \"kmic\", \"state\": {\"model\": "
                   : "{\"model\": ");
    strcat(json, "{\"$type\": \"micropass\", \"lanes\": [{\"snapins\": "
                 "{\"snapins\": [");
  }
  /* the innermost empty: past it ctui's JSON nests too deep to read */
  for (int i = deep - 1; i >= 0; i--) {
    strcat(json, i ? "]}}]}}}" : "]}}]}}");
  }
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(json, &ch, &made);
  DAW_TEST_ASSERT(is(d, DAW_EFFECT_RACK) &&
                      strstr(lines, "containers nested past 6 deep"),
                  "nested past 6 deep: the rest a placeholder (%s)", made);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  if (getenv("KHS_SEEDS")) {
    seeds(getenv("KHS_SEEDS"));
  } else {
    test_values();
    test_modules();
    test_lanes();
    test_refused();
    test_truncated();
    test_zip_mem();
    test_disperser();
    test_limiter();
    test_distortion();
    test_convolver();
    test_multipass();
    test_snap_heap();
    test_macros();
    test_dynamics();
    test_dynamics_macros();
    test_nested();
  }
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
