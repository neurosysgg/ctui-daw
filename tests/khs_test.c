/* Kilohearts' plugin states (import/khs/khs.h; notes/vst-replace.md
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
#include "engine/effects/eq3.h"
#include "engine/effects/graphiceq.h"
#include "engine/effects/updown.h"
#include "engine/model.h"
#include "fx/shape.h"
#include "import/khs/khs.h"
#include "import/khs/khs_build.h"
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
/* the song's starting tempo made_of builds at (0 unknown) */
static double made_bpm;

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
  DAW_KHS_BUILD b = {
      .name = "Plug", .report = collect, .p = proj, .bpm = made_bpm};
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
                      near(pv(d, "release"), 23) && pv(d, "lookahead") == 3 &&
                      pv(d, "release law") == 1 && !strcmp(made, "our limiter"),
                  "Limiter at unity: ours alone, a 0 dB ceiling, its "
                  "release in ms, Kilohearts' 2 ms and release law");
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
          !strcmp(made, "our limiter, a Gain Tool after it"),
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
      "pre under the threshold: a Gain Tool before (ours can't cut), "
      "threshold x post after");
  d = made_of("{\"model\": {\"$type\": \"limiter\", \"threshold\": \"0\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(!d && ch && ch->n_devices == 0 &&
                      strstr(lines, "out of range"),
                  "a threshold of 0: nothing made, reported");
}

/* Bitcrush: its knobs in their units (a project's); an ADC
 * between off and full reported */
static void test_bitcrush(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      "{\"model\": {\"$type\": \"bitcrush\", \"dither_amount\": \"0.365\", "
      "\"bit_depth\": \"11.95\", \"sample_rate\": \"16521.686\", "
      "\"adc_quality\": \"1\", \"mix2\": \"0.4\", \"dac_quality\": \"0\", "
      "\"quantize\": \"1\"}}",
      &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.bitcrush") && near(pv(d, "rate"), 16521.686) &&
          near(pv(d, "bits"), 11.95) && pv(d, "adc quality") == 100 &&
          pv(d, "dac quality") == 0 && near(pv(d, "dither"), 36.5) &&
          pv(d, "quantize") == 100 && near(pv(d, "dry/wet"), 40) && !lines[0] &&
          !strcmp(made, "our Bitcrush"),
      "Bitcrush: rate, bits, dither, mix in its units; nothing "
      "reported");
  d = made_of("{\"model\": {\"$type\": \"bitcrush\", \"adc_quality\": "
              "\"0.6\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.bitcrush") && near(pv(d, "adc quality"), 60) &&
                      pv(d, "bits") == 16 && pv(d, "dry/wet") == 100 &&
                      strstr(lines, "ADC / DAC"),
                  "an ADC at 60 %%: reported; the rest Kilohearts' defaults");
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
                      pv(d, "curve") == UDSP_SHAPE_QUINTIC &&
                      pv(d, "output") == 0 && near(pv(d, "dry/wet"), 50) &&
                      pv(d, "dynamics") == 0 && pv(d, "dc filter") == 1 &&
                      !lines[0] && !strcmp(made, "our saturator"),
                  "Distortion: saturate the quintic, its drive in dB, its "
                  "mix, the DC filter 30 Hz; nothing reported");
  static const struct {
    const char *type;
    int curve;
  } types[] = {{"overdrive", UDSP_SHAPE_TANH},
               {"hardclip", UDSP_SHAPE_HARD},
               {"sine", UDSP_SHAPE_FOLD}};
  for (int i = 0; i < 3; i++) {
    char json[200];
    snprintf(json, sizeof json,
             "{\"model\": {\"$type\": \"distortion\", \"type\": \"%s\"}}",
             types[i].type);
    d = made_of(json, &ch, &made);
    DAW_TEST_ASSERT(is(d, "daw.saturator") &&
                        pv(d, "curve") == (float)types[i].curve && !lines[0],
                    "%s: curve %d, nothing reported", types[i].type,
                    types[i].curve);
  }
  d = made_of("{\"model\": {\"$type\": \"distortion\"}}", &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") && pv(d, "curve") == UDSP_SHAPE_TANH &&
                      near(pv(d, "drive"), 20 * log10(2)) &&
                      pv(d, "dynamics") == 50 && pv(d, "dc filter") == 1 &&
                      pv(d, "oversampling") == 2,
                  "knobs left out: Kilohearts' defaults (overdrive, drive "
                  "2, dynamics 50 %%, the DC filter on); the plugin's "
                  "oversampling and filters");
  d = made_of("{\"model\": {\"$type\": \"distortion\", \"type\": \"sine\", "
              "\"drive\": \"0.5\", \"bias\": \"-0.5\", \"spread\": \"0.2\", "
              "\"dynamics\": \"1\", \"dc_filter\": \"false\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") &&
                      near(pv(d, "drive"), 20 * log10(0.5 * 1.5707963)) &&
                      near(pv(d, "bias"), -0.5 * 1.5707963) &&
                      near(pv(d, "spread"), 0.2 * 1.5707963) &&
                      pv(d, "dynamics") == 100 && pv(d, "dc filter") == 2 &&
                      !lines[0],
                  "sine: our fold, drive, bias and spread times pi / 2; "
                  "dynamics, the DC filter off; one device, a drive under 0 "
                  "dB ours");
  d = made_of("{\"model\": {\"$type\": \"distortion\", \"type\": "
              "\"foldback\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") && pv(d, "curve") == UDSP_SHAPE_FOLD &&
                      strstr(lines, "foldback: our fold curve, the nearest"),
                  "foldback: the fold, reported");
  d = made_of("{\"model\": {\"$type\": \"distortion\", \"drive\": \"1000\"}}",
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.saturator") && pv(d, "drive") == 36 &&
                      strstr(lines, "held to our 36"),
                  "a drive past ours: held, reported");
  d = made_of("{\"model\": {\"$type\": \"resonator\"}}", &ch, &made);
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
          near(pv(d, "dry/wet"), 50) && pv(d, "reverse") == 1 &&
          near(pv(d, "gain"), -3.5 - 6.4 * log10(0.6)),
      "its trims, size, fades (shares of what's heard), "
      "feedback, tone, pre-delay, mix, reverse; its loudness (-3.5 dB, "
      "size^-0.32 from 60 %%)");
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
#define MOD(module, path, k, amount)                                           \
  "{\"target\": {\"module\": \"" module "\", \"path\": {\"entries\": [" path   \
  "]}}, \"source\": {\"path\": {\"entries\": [\"macros\", \"" k                \
  "\", \"modulation_source\"]}}, \"amount\": \"" amount                        \
  "\", \"enabled\": \"true\"}"
#define MACRO(v, mode)                                                         \
  "{\"name\": \"M\", \"value\": \"" v "\", \"range_mode\": \"" mode "\"}"
#define PLAIN(ins) LANE("1", "0", "1", "false", "true", ins)
#define SNAP(model) "{\"type_id\": \"kxxx\", \"state\": {\"model\": " model "}}"
#define DISPERSER "{\"$type\": \"disperser\", \"order\": \"4\"}"
#define GAIN(g) "{\"$type\": \"gain\", \"gain\": \"" g "\"}"
#define RESONATOR "{\"$type\": \"resonator\"}"

#define MULTIPASS                                                                                              \
  "{\"model\": {\"$type\": \"multipass\", \"split_1_frequency\": "                                             \
  "\"100\", \"split_2_frequency\": \"500\", \"split_3_frequency\": "                                           \
  "\"2000\", \"split_4_frequency\": \"8000\", \"master\": {\"gain\": "                                         \
  "\"1\", \"mix\": \"0.25\"}, \"lanes\": [" LANE("0.5", "0", "1", "false", "true", SNAP(DISPERSER)) ", " LANE( \
      "1", "0", "1", "true", "true",                                                                           \
      SNAP(                                                                                                    \
          DISPERSER)) ", " PLAIN(SNAP(RESONATOR)) ", " PLAIN("") ", " PLAIN(SNAP(GAIN("2"))) ", " PLAIN(SNAP(GAIN("0.5"))) ", " PLAIN(SNAP("{\"$type\": \"limiter\"}")) "]}}"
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
/* v4d's modules in one Snap Heap, a macro on each of three */
static const char INNER[] =
    "{\"model\": {\"$type\": \"micropass\", \"macros\": [{\"value\": \""
    "0.7\", \"range_mode\": \"bipolar\"}], \"globals\": {\"numModulatio"
    "ns\": \"3\", \"modulations\": [{\"target\": {\"module\": \"1\", \""
    "path\": {\"entries\": [\"cutoff\"]}}, \"source\": {\"path\": {\"en"
    "tries\": [\"macros\", \"0\", \"modulation_source\"]}}, \"amount\":"
    " \"0.3\", \"enabled\": \"true\"}, {\"target\": {\"module\": \"2\","
    " \"path\": {\"entries\": [\"pan\"]}}, \"source\": {\"path\": {\"en"
    "tries\": [\"macros\", \"0\", \"modulation_source\"]}}, \"amount\":"
    " \"-0.5\", \"enabled\": \"true\"}, {\"target\": {\"module\": \"9\""
    ", \"path\": {\"entries\": [\"attack\"]}}, \"source\": {\"path\": {"
    "\"entries\": [\"macros\", \"0\", \"modulation_source\"]}}, \"amoun"
    "t\": \"0.4\", \"enabled\": \"true\"}]}, \"lanes\": [{\"gain\": \"1"
    "\", \"pan\": \"0\", \"mix\": \"1\", \"mute\": \"false\", \"solo\":"
    " \"false\", \"enabled\": \"true\", \"snapins\": {\"snapins\": [{\""
    "instance_id\": \"1\", \"state\": {\"model\": {\"$type\": \"filter"
    "\", \"type\": \"high_pass\", \"slope\": \"2\"}}}, {\"instance_id\""
    ": \"2\", \"state\": {\"model\": {\"$type\": \"delay\", \"duck\": "
    "\"1\"}}}, {\"instance_id\": \"3\", \"state\": {\"model\": {\"$type"
    "\": \"chorus\"}}}, {\"instance_id\": \"4\", \"state\": {\"model\":"
    " {\"$type\": \"unison\", \"detune\": \"1\"}}}, {\"instance_id\": "
    "\"5\", \"state\": {\"model\": {\"$type\": \"reverb\"}}}, {\"instan"
    "ce_id\": \"6\", \"state\": {\"model\": {\"$type\": \"stereo\", \"m"
    "id\": \"0\"}}}, {\"instance_id\": \"7\", \"state\": {\"model\": {"
    "\"$type\": \"quick_eq\"}}}, {\"instance_id\": \"8\", \"state\": {"
    "\"model\": {\"$type\": \"flanger\", \"barberpole\": \"true\"}}}, {"
    "\"instance_id\": \"9\", \"state\": {\"model\": {\"$type\": \"trans"
    "ient_shaper\"}}}, {\"instance_id\": \"10\", \"state\": {\"model\":"
    " {\"$type\": \"reverser\"}}}, {\"instance_id\": \"11\", \"state\":"
    " {\"model\": {\"$type\": \"frequency_shifter\"}}}, {\"instance_id"
    "\": \"12\", \"state\": {\"model\": {\"$type\": \"pitch_shift\"}}},"
    " {\"instance_id\": \"13\", \"state\": {\"model\": {\"$type\": \"ph"
    "aser\"}}}]}}]}}";

/* single modules as the plugins write them: the version block, a
 * convolver's factory sample, a trance gate's rate, a disperser's order */
#define VERSION(id)                                                            \
  "\"version\": {\"format\": \"1\", \"plugin\": \"" id "\", \"sdk\": "         \
  "\"24\"}, \"preset\": {\"path\": \"\", \"name\": \"\", \"edited\": "         \
  "\"true\"}, "
static const char CONVOLVER[] = "{" VERSION(
    "1020") "\"model\": {\"tone\": \"0\", \"mix\": \"1\", "
            "\"size\": \"0.5\", \"feedback\": \"0.6\", \"pre_delay\": "
            "{\"numerator\":"
            " \"0\", \"time\": \"0\", \"$type\": \"pre_delay\", "
            "\"denominator\": "
            "\"denominator_16\", \"sync_mode\": \"time\"}, \"trim_start\": "
            "\"0\", "
            "\"trim_end\": \"0.5\", \"fade_out\": \"1\", \"fade_in\": \"0\", "
            "\"reverse\": \"false\", \"sample_name\": \"Hall\", \"sample\": "
            "{\"$type\":"
            " \"data_slot\", \"data\": {\"$type\": \"sample_reference\", "
            "\"path\": "
            "[\"factory\", \"Spaces\", \"Hall.flac\"], \"edited\": "
            "\"false\"}}, "
            "\"$type\": \"convolver\"}}";
static const char TRANCE_GATE[] = "{" VERSION(
    "1052") "\"model\": {\"attack\": \"0.02\", \"decay\": \"0.1\", "
            "\"sustain\": \"0.5\", \"depth\": \"1\", \"release\": \"0.02\", "
            "\"rate\": "
            "\"one_32th\", \"swing\": \"0.5\", \"pattern\": \"1\", "
            "\"globals\": "
            "{\"numModulations\": \"0\", \"modulations\": []}, \"$type\": "
            "\"trance_gate\"}}";
static const char DISPERSER_ALONE[] =
    "{" VERSION("1053") "\"model\": {\"defaults\": {\"enabled\": \"true\", "
                        "\"$type\": \"defaults\"}, \"order\": \"6\", "
                        "\"cutoff\": \"1200\", \"q\": "
                        "\"1.2\", \"$type\": \"disperser\"}}";

static void seeds(const char *to) {
  static const char *const json[] = {LIMITER,     HEAP,           MULTIPASS,
                                     SNAP_HEAP,   INNER,          CONVOLVER,
                                     TRANCE_GATE, DISPERSER_ALONE};
  static const char *const names[] = {
      "made-limiter", "made-heap",      "made-multipass",  "made-snap-heap",
      "made-inner",   "made-convolver", "made-trancegate", "made-disperser"};
  char path[600];
  /* state.json's text alone, the fuzzer's other input */
  snprintf(path, sizeof path, "%s/made-multipass.json", to);
  FILE *j = fopen(path, "wb");
  if (j) {
    fputs(MULTIPASS, j);
    fclose(j);
  }
  for (int i = 0; i < 8; i++) {
    size_t n = 0;
    uint8_t *s = json_state(json[i], i, &n);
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

/* a Multipass: its pre lane (6), its five bands split where it says, at
 * 24 dB as our crossover (measured) -- a band's gain its chain's, one muted
 * silent (measured; its snap-ins bypassed), a Resonator a placeholder holding
 * its model --, its post lane (7); its master's mix the rack's own dry /
 * wet, its dry through the bands' crossover (measured) */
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
          d->params[DAW_RACK_GAIN] == 0.0f && d->dry_bands &&
          is(pre, "daw.utility") && near(pv(pre, "gain"), -6.0206) &&
          is(post, "daw.limiter") && wet->n_devices == 3,
      "a Multipass: our rack, its master's mix its dry / wet (the dry "
      "through the bands' crossover), lane 6 before the bands, lane 7 after");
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
  DAW_TEST_ASSERT(vol(b1, 0.5) && is(dev(b1, 0), "daw.disperser") &&
                      !dev(b1, 0)->bypass && !b1->mixer.mute &&
                      b2->mixer.mute && dev(b2, 0) && dev(b2, 0)->bypass &&
                      pl && !strcmp(pl->format, "kilohearts") &&
                      !strcmp(pl->id, "kxxx") &&
                      !strcmp(pl->name, "Resonator") && b4->n_devices == 0,
                  "a band's gain its chain's, a muted one silent, "
                  "a Resonator a placeholder, an empty band empty");
  DAW_TEST_ASSERT(
      !strcmp(made, "our rack, its bands: 5 snap-ins ours, 1 placeholder") &&
          strstr(lines, "a Resonator inside: none of our devices for it yet"),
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
/* a Snap Heap's macros onto ours: a unipolar one on a Distortion's mix
 * (0 + 1 at 0.5: 50 %), a bipolar one on a Gain (0 dB +-0.2 of its
 * -30..+30 dB: at 0.25, -6 dB), an inverted one on a nested Multipass'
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
  DAW_TEST_ASSERT(is(gain, "daw.utility") && near(pv(gain, "gain"), -6),
                  "a bipolar one on a Gain: -6 dB at 0.25 (%g)",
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
 * expansion; 0 infinity), its times' multipliers as our ms (attack m -
 * 0.3, release through the fitted points: measured), the power detector and
 * its 2.9 ms lookahead, the rest in its units, what's past ours held and
 * reported */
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
          near(pv(d, "attack"), 0.1) &&
          near(pv(d, "release"),
               31.62 * pow(100 / 31.62,
                           log(3.11 / 2.236068) / log(5 / 2.236068))) &&
          pv(d, "detector") == UD_POWER && near(pv(d, "lookahead"), 2.8958) &&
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

/* a Dynamics' knobs under a container's macros (its knobs' laws
 * measured): an inverted one at 1 on its high ratio (Comp: 1.03:1 at 0,
 * its own 28.7:1 at 1), a unipolar one at 0 on its attack (its 20 % to
 * the knob's top, 500 %: 0.1 .. 4.7 ms ours), one at 0.5 on its low
 * ratio (1:1 a quarter of the knob on: 30^-0.5, 5.48:1) */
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
                      fabs(m->min - 1.03049) < 1e-3 &&
                      fabs(m->max - 1 / 0.034856144) < 1e-2 &&
                      fabs(pv(dy, "high ratio") - 1 / 0.034856144) < 1e-2,
                  "Comp on the high ratio: %g .. %g, at 1 %g", m ? m->min : -1,
                  m ? m->max : -1, dy ? (double)pv(dy, "high ratio") : -1.0);
  const int at = dy ? daw_param_index(dy->type, "attack") : -1;
  m = at >= 0 ? daw_macro_of(proj, dy->id, (uint32_t)at, &rack) : NULL;
  DAW_TEST_ASSERT(m && near(m->min, 0.1) && near(m->max, 4.7) &&
                      near(pv(dy, "attack"), 0.1),
                  "the attack: 0.1 .. 4.7 ms, at 0 its 0.1");
  DAW_TEST_ASSERT(fabs(pv(dy, "low ratio") - sqrt(30.0)) < 1e-2,
                  "the low ratio half way to infinity: %g",
                  dy ? (double)pv(dy, "low ratio") : -1.0);
}

/* v4d1: the inner modules onto what exists, from the corpus' states */
#define M(body) "{\"model\": {" body "}}"

static void test_filter(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(M("\"$type\": \"filter\", \"cutoff\": \"679.3036\", "
                            "\"gain\": \"6\", \"q\": \"0.6827568\", \"slope\": "
                            "\"2\", \"type\": \"high_pass\""),
                          &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.eq8") && pv(d, "band1 on") == 1 && pv(d, "band1 shape") == 1 &&
          pv(d, "band2 on") == 1 && pv(d, "band2 shape") == 1 &&
          pv(d, "band3 on") == 0 && pv(d, "band8 on") == 0 &&
          near(pv(d, "band1 freq"), 679.3036) &&
          near(pv(d, "band2 freq"), 679.3036) &&
          fabs(pv(d, "band1 q") - 0.541196) < 1e-4 &&
          fabs(pv(d, "band2 q") - 1.306563 * 0.6827568 * 1.4142136) < 1e-4 &&
          !strcmp(made, "our Parametric EQ, a band a stage") && !lines[0],
      "a high pass of slope 2: two 12 dB cuts, the Butterworth's "
      "Qs, the second at q's share (%g, %g)",
      d ? (double)pv(d, "band1 q") : -1.0, d ? (double)pv(d, "band2 q") : -1.0);
  d = made_of(M("\"$type\": \"filter\", \"cutoff\": \"3298.5625\", \"gain\": "
                "\"-6.5351167\", \"q\": \"1.5225943\", \"slope\": \"3\", "
                "\"type\": \"peak\""),
              &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.eq8") && pv(d, "band1 shape") == 3 &&
          near(pv(d, "band1 gain"), -6.5351167) &&
          near(pv(d, "band1 q"), 1.5225943) && pv(d, "band2 on") == 0 &&
          strstr(lines, "a Filter's slope of 3 on a peak: one band"),
      "a peak: one bell at its gain and q, a slope reported");
  d = made_of(M("\"$type\": \"filter\", \"cutoff\": \"4862.9\", \"q\": "
                "\"0.33\", \"type\": \"low_pass\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq8") && pv(d, "band1 shape") == 6 &&
                      near(pv(d, "band1 q"), 0.33) && pv(d, "band2 on") == 0,
                  "a low pass of slope 1: one 12 dB high cut at q");
  d = made_of(M("\"$type\": \"filter\", \"cutoff\": \"1000\", \"q\": \"2\", "
                "\"gain\": \"6\", \"type\": \"band_pass\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq8") && pv(d, "band1 shape") == 8 &&
                      near(pv(d, "band1 q"), 2) &&
                      fabs(pv(d, "output") - 6.0206) < 1e-3,
                  "a band pass at q 2: its peak +6.02 dB, the output's");
  d = made_of(M("\"$type\": \"filter\", \"cutoff\": \"4862.9\", \"q\": "
                "\"0.33\", \"type\": \"low_pass\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq8") && pv(d, "output") == 0,
                  "  ... a low pass's output untouched");
  d = made_of(M("\"$type\": \"filter\", \"type\": \"comb\""), &ch, &made);
  DAW_TEST_ASSERT(!d && ch->n_devices == 0 &&
                      strstr(lines, "a Filter's comb: none of Parametric EQ's"),
                  "a type we lack: nothing made, reported");
}

/* the Formant Filter (vocal_filter) as EQ Eight, measured exact: its
 * frequencies two bands at Q -- Lows / Highs on bells of 20 log10 Q dB,
 * off 12 dB cuts; a Q past EQ Eight's 18 dB held, reported */
static void test_formant(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(M("\"$type\": \"vocal_filter\", \"cutoff_1\": "
                            "\"508.1425\", \"cutoff_2\": \"615.352\", "
                            "\"q\": \"4.3733873\", \"lows\": \"true\", "
                            "\"highs\": \"true\""),
                          &ch, &made);
  const double db = 20 * log10(4.3733873);
  DAW_TEST_ASSERT(
      is(d, "daw.eq8") && pv(d, "band1 on") == 1 && pv(d, "band1 shape") == 3 &&
          pv(d, "band2 on") == 1 && pv(d, "band2 shape") == 3 &&
          pv(d, "band3 on") == 0 && near(pv(d, "band1 freq"), 508.1425) &&
          near(pv(d, "band2 freq"), 615.352) && near(pv(d, "band1 gain"), db) &&
          near(pv(d, "band2 gain"), db) && near(pv(d, "band1 q"), 4.3733873) &&
          near(pv(d, "band2 q"), 4.3733873) &&
          !strcmp(made, "our Parametric EQ") && !lines[0],
      "the corpus' template: two bells at its formants, %.2f dB at q", db);
  d = made_of(M("\"$type\": \"vocal_filter\", \"cutoff_1\": \"300\", "
                "\"cutoff_2\": \"2000\", \"q\": \"2\", \"lows\": "
                "\"false\", \"highs\": \"false\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq8") && pv(d, "band1 shape") == 1 &&
                      pv(d, "band2 shape") == 6 && near(pv(d, "band1 q"), 2) &&
                      near(pv(d, "band2 freq"), 2000),
                  "Lows and Highs off: a 12 dB low cut and high cut at q");
  d = made_of(M("\"$type\": \"vocal_filter\", \"q\": \"16\""), &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq8") && near(pv(d, "band1 gain"), 18) &&
                      near(pv(d, "band1 freq"), 550) &&
                      strstr(lines, "a Formant Filter's Q of 16.0: its peaks"),
                  "Q 16: its 24 dB held to 18, reported; the defaults' "
                  "550 Hz");
}

static void test_delay(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"delay\", \"delay_denominator\": \"denominator_16\", "
        "\"delay_numerator\": \"2\", \"delay_time\": \"0.2\", \"duck\": "
        "\"1\", \"feedback\": \"0.5\", \"mix\": \"0.2904762\", \"pan\": "
        "\"-0.25\", \"ping_pong\": \"true\", \"sync_mode\": \"sync\", "
        "\"tone\": \"0.42095268\""),
      &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.delay") && pv(d, "sync") == 1 && pv(d, "div left") == 5 &&
          pv(d, "div right") == 5 && pv(d, "link") == 1 &&
          pv(d, "ping pong") == 2 && near(pv(d, "feedback"), 50) &&
          pv(d, "filter") == 0 && near(pv(d, "dry/wet"), 29.04762) &&
          near(pv(d, "duck"), 100) && near(pv(d, "pan"), -0.25) &&
          near(pv(d, "tone"), 42.095268) && pv(d, "duck mode") == 1 &&
          pv(d, "pan law") == 1 && !strcmp(made, "our delay") && !lines[0],
      "2/16 synced: our 1/8, ping-pong crossed, ducked, panned, "
      "its tone; nothing reported");
  d = made_of(M("\"$type\": \"delay\", \"delay_denominator\": "
                "\"denominator_8t\", \"delay_numerator\": \"1\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.delay") && pv(d, "div left") == 4 && !lines[0],
                  "1/8t: our 1/8T");
  d = made_of(
      M("\"$type\": \"delay\", \"delay_time\": \"0.01\", \"sync_mode\": "
        "\"ms\""),
      &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.delay") && pv(d, "sync") == 0 &&
                      near(pv(d, "time left"), 10) &&
                      near(pv(d, "time right"), 10),
                  "in ms: 10 ms both sides");
  d = made_of(M("\"$type\": \"delay\", \"delay_denominator\": "
                "\"denominator_16\", \"delay_numerator\": \"5\", "
                "\"delay_time\": \"0.3\", \"feedback\": \"1\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.delay") && pv(d, "sync") == 0 &&
                      near(pv(d, "time left"), 300) &&
                      near(pv(d, "feedback"), 95) &&
                      strstr(lines, "division (1.25 beats): none of ours") &&
                      strstr(lines, "feedback of 100 %: held to our 95"),
                  "5/16: none of our divisions, its ms; feedback held");
  made_bpm = 140;
  d = made_of(M("\"$type\": \"delay\", \"delay_denominator\": "
                "\"denominator_32\", \"delay_numerator\": \"7\", "
                "\"delay_time\": \"0.3\", \"sync_mode\": \"sync\""),
              &ch, &made);
  made_bpm = 0;
  DAW_TEST_ASSERT(is(d, "daw.delay") && pv(d, "sync") == 0 &&
                      near(pv(d, "time left"), 375) &&
                      near(pv(d, "time right"), 375) &&
                      strstr(lines, "division (0.875 beats): none of ours, "
                                    "as 375.0 ms at the song's starting tempo"),
                  "7/32 at 140 BPM: none of our divisions, 375 ms (not the "
                  "state's 300)");
}

static void test_chorus_reverb(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"chorus\", \"delay\": \"0.0012553268\", \"depth\": "
        "\"0.0010629073\", \"mix\": \"1\", \"multiTap\": \"true\", \"rate\": "
        "\"2.6035788\", \"spread\": \"0.5313012\""),
      &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.chorus") && pv(d, "mode") == 1 &&
          near(pv(d, "rate"), 2.6035788) && near(pv(d, "depth"), 1.0629073) &&
          near(pv(d, "delay"), 1.2553268) && near(pv(d, "width"), 53.13012) &&
          near(pv(d, "dry/wet"), 100) && !lines[0],
      "a multi-tap Chorus: our ensemble, its times in ms");
  d = made_of(M("\"$type\": \"chorus\", \"delay\": \"0.00077798305\", "
                "\"multiTap\": \"false\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.chorus") && pv(d, "mode") == 0 &&
                      near(pv(d, "delay"), 1) &&
                      strstr(lines, "delay of 0.78 ms: held to our 1 .. 30"),
                  "a 0.78 ms delay held to our 1, reported");
  d = made_of(M("\"$type\": \"unison\", \"detune\": \"1\", \"mix\": "
                "\"0.25\", \"spread\": \"1\", \"voices\": \"16\", "
                "\"motion\": \"random\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.ensemble") && near(pv(d, "voices"), 16) &&
                      near(pv(d, "detune"), 100) &&
                      near(pv(d, "spread"), 100) && pv(d, "motion") == 1 &&
                      near(pv(d, "dry/wet"), 25) && !lines[0],
                  "an Ensemble: ours, its knobs as they are");
  d = made_of(M("\"$type\": \"unison\""), &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.ensemble") && near(pv(d, "voices"), 6) &&
                      near(pv(d, "detune"), 25) && near(pv(d, "spread"), 50) &&
                      pv(d, "motion") == 0 && near(pv(d, "dry/wet"), 100),
                  "a bare one: Kilohearts' defaults");
  d = made_of(M("\"$type\": \"reverb\", \"damping\": \"24\", \"decay\": "
                "\"2.0565355\", \"early\": \"0.25\", \"mix\": \"0.13983631\", "
                "\"size\": \"0.93159235\", \"width\": \"1\""),
              &ch, &made);
  /* its measured laws: the T60, ours 156.1 % of its size, 0.8955 dB/s
   * of shelf a % of damping, the tail's level, equal power */
  const double t60 = 1.1015 * 2.0565355 + 0.0343 * 0.93159235 +
                     0.0176 * 0.93159235 / 2.0565355 - 0.0098;
  DAW_TEST_ASSERT(
      is(d, "daw.reverb") && near(pv(d, "decay"), t60) &&
          near(pv(d, "size"), 0.93159235 * 156.1) && pv(d, "damp mode") == 1 &&
          near(pv(d, "damping"), 983) && near(pv(d, "shelf"), 0.8955 * 24) &&
          near(pv(d, "early"), 25) && pv(d, "mix law") == 1 &&
          pv(d, "modulation") == 0 && pv(d, "low cut") == 20 &&
          pv(d, "high cut") == 20000 && near(pv(d, "dry/wet"), 13.983631) &&
          !lines[0],
      "a Reverb: its T60 (%.3f s), size, shelf, early, the tail's "
      "level %.2f dB, equal power",
      d ? (double)pv(d, "decay") : -1.0, d ? (double)pv(d, "diffuse") : 0.0);
}

static void test_stereo(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"stereo\", \"mid\": \"0\", \"pan\": \"0\", \"width\": "
        "\"6\""),
      &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.utility") && pv(d, "width mode") == 1 &&
                      pv(d, "mid/side") == 100 &&
                      fabs(pv(d, "gain") - 20 * log10(6)) < 1e-3,
                  "no mid, a side of 6: the side alone, +15.6 dB");
  d = made_of(M("\"$type\": \"stereo\", \"mid\": \"0.5\", \"width\": \"1\", "
                "\"pan\": \"0.3\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.utility") && pv(d, "width mode") == 0 &&
                      near(pv(d, "width"), 200) &&
                      fabs(pv(d, "gain") + 6.0206) < 1e-3 &&
                      near(pv(d, "balance"), 0.3),
                  "a mid of 0.5, a side of 1: 200 %% wide at -6 dB, panned");
  d = made_of(M("\"$type\": \"stereo\", \"mid\": \"1\", \"width\": \"0\""), &ch,
              &made);
  DAW_TEST_ASSERT(is(d, "daw.utility") && pv(d, "width") == 0 &&
                      pv(d, "gain") == 0 && pv(d, "mute") == 0,
                  "mid alone: 0 %% wide");
  d = made_of(M("\"$type\": \"stereo\", \"mid\": \"0\", \"width\": \"0\""), &ch,
              &made);
  DAW_TEST_ASSERT(is(d, "daw.utility") && pv(d, "mute") == 1, "neither: muted");
}

/* v4d2: a 3-Band EQ as our EQ Three shaped as its shelves; Bright on its
 * high gain (bipolar, a third of the knob: +-16 dB, measured, so +-10.7) */
static void test_three_band(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"quick_eq\", \"high_gain\": \"2.4276276\", "
        "\"high_split\": \"1678.9203\", \"low_gain\": \"0\", \"low_split\": "
        "\"220\", \"mid_gain\": \"-2.9509802\""),
      &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.eq3") && near(pv(d, "low"), 0) &&
          near(pv(d, "mid"), -2.9509802) && near(pv(d, "high"), 2.4276276) &&
          near(pv(d, "freq low"), 220) && near(pv(d, "freq high"), 1678.9203) &&
          near(pv(d, "shape"), DAW_EQ3_SHELVES) &&
          !strcmp(made, "our 3-Band EQ") && !lines[0],
      "a 3-Band EQ: its splits and gains");
  d = made_of(M("\"$type\": \"quick_eq\", \"high_gain\": \"30\", "
                "\"low_split\": \"10\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.eq3") && near(pv(d, "high"), 24) &&
                      near(pv(d, "freq low"), 20) &&
                      strstr(lines, "high gain of 30.0 dB: held to our 24") &&
                      strstr(lines, "splits 10 / 2500 Hz: held to ours"),
                  "past our ranges: held, reported");
  d = made_of(
      "{\"model\": {\"$type\": \"micropass\", \"macros\": [" MACRO(
          "0.9",
          "bipolar") "], \"globals\": {\"numModulations\": \"1\", "
                     "\"modulations\": [" MOD(
                         "1", "\"high_gain\"", "0",
                         "0.33289492") "]}, "
                                       "\"lanes\": "
                                       "[" PLAIN(
                                           "{"
                                           "\"instance_id\": \"1\", \"state\": "
                                           "{\"model\": {\"$type\": "
                                           "\"quick_eq\", \"high_gain\": "
                                           "\"0\"}}}") "]}}",
      &ch, &made);
  const DAW_DEVICE *eq = dev(chain(d, 0), 0);
  DAW_DEVICE *rack = NULL;
  const int hg = eq ? daw_param_index(eq->type, "high") : -1;
  const DAW_MACRO_MAP *m =
      hg >= 0 ? daw_macro_of(proj, eq->id, (uint32_t)hg, &rack) : NULL;
  DAW_TEST_ASSERT(
      is(eq, "daw.eq3") && m && fabs(m->min + 0.33289492 * 32) < 1e-3 &&
          fabs(m->max - 0.33289492 * 32) < 1e-3 &&
          fabs(pv(eq, "high") - 0.8 * 0.33289492 * 32) < 1e-3,
      "Bright on the high gain: -10.7 .. +10.7 dB, at 0.9 +8.5 (%g .. "
      "%g, %g)",
      m ? m->min : -1.0, m ? m->max : -1.0, eq ? (double)pv(eq, "high") : -1.0);
}

/* Carve EQ as our Graphic EQ: its two curves, mode, mix and gain; the
 * template's Post EQ macro on its mix and gain (the paths a member's
 * member: current_state/mix) */
static void carve_json(char *out, size_t cap, const char *mode, const char *mix,
                       double a0, double b0) {
  size_t at = (size_t)snprintf(
      out, cap,
      "{\"$type\": \"graphic_eq\", \"current_state\": {\"eq_mode\": \"%s\", "
      "\"mix\": \"%s\", \"gain\": \"-1.5\", \"$type\": \"sub_state\"",
      mode, mix);
  for (int c = 0; c < 2; c++) {
    at += (size_t)snprintf(out + at, cap - at, ", \"band_%c\": [", "ab"[c]);
    for (int i = 0; i < GEQ_BANDS; i++) {
      at += (size_t)snprintf(out + at, cap - at, "%s{\"gain\": \"%g\"}",
                             i ? ", " : "",
                             i == 0 ? (c ? b0 : a0) : 0.25 * (i % 3));
    }
    at += (size_t)snprintf(out + at, cap - at, "]");
  }
  snprintf(out + at, cap - at, "}}");
}

static void test_carve(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  static char m[4096], json[8192];
  carve_json(m, sizeof m, "left_right", "0.5350259", -1.0525346, 20);
  snprintf(json, sizeof json, "{\"model\": %s}", m);
  DAW_DEVICE *d = made_of(json, &ch, &made);
  DAW_TEST_ASSERT(
      is(d, "daw.graphiceq") && near(pv(d, "a 20"), -1.0525346) &&
          near(pv(d, "b 20"), 16) && near(pv(d, "a 25"), 0.25) &&
          near(pv(d, "b 31.5"), 0.5) && near(pv(d, "a 20k"), 0) &&
          pv(d, "mode") == 0 && near(pv(d, "amount"), 53.50259) &&
          near(pv(d, "output"), -1.5) && !strcmp(made, "our Graphic EQ") &&
          strstr(lines, "curve past +-16 dB: held there"),
      "a Carve EQ: both curves, left / right, mix 53.5 %%, gain -1.5 dB; "
      "past 16 dB held, reported");
  carve_json(m, sizeof m, "mid_side", "0", 0.5, 0.5);
  static const char MIX[] =
      MOD("1", "\"current_state\", \"mix\"", "0", "0.5245503");
  static const char GAIN_[] =
      MOD("1", "\"current_state\", \"gain\"", "0", "-0.03820306");
  static const char LANES[] =
      PLAIN("{\"instance_id\": \"1\", \"state\": {\"model\": %s}}");
  char lanes[4500];
  snprintf(lanes, sizeof lanes, LANES, m);
  snprintf(json, sizeof json,
           "{\"model\": {\"$type\": \"micropass\", \"macros\": [%s], "
           "\"globals\": {\"numModulations\": \"2\", \"modulations\": "
           "[%s, %s]}, \"lanes\": [%s]}}",
           MACRO("1", "unipolar"), MIX, GAIN_, lanes);
  d = made_of(json, &ch, &made);
  const DAW_DEVICE *eq = dev(chain(d, 0), 0);
  DAW_DEVICE *rack = NULL;
  const int am = eq ? daw_param_index(eq->type, "amount") : -1,
            og = eq ? daw_param_index(eq->type, "output") : -1;
  const DAW_MACRO_MAP *mm =
      am >= 0 ? daw_macro_of(proj, eq->id, (uint32_t)am, &rack) : NULL;
  const DAW_MACRO_MAP *mo =
      og >= 0 ? daw_macro_of(proj, eq->id, (uint32_t)og, &rack) : NULL;
  DAW_TEST_ASSERT(
      is(eq, "daw.graphiceq") && pv(eq, "mode") == 1 && mm && mo &&
          fabs(mm->min) < 1e-3 && fabs(mm->max - 52.45503) < 1e-3 &&
          fabs(mo->min + 1.5) < 1e-3 &&
          fabs(mo->max + 1.5 + 0.03820306 * 60) < 1e-3 &&
          fabs(pv(eq, "amount") - 52.45503) < 1e-3,
      "Post EQ on the mix and the gain: amount 0 .. %g %%, output %g .. %g "
      "dB, at 1 %g %%",
      mm ? mm->max : -1.0, mo ? mo->min : -1.0, mo ? mo->max : -1.0,
      eq ? (double)pv(eq, "amount") : -1.0);
}

/* v4d3: the Phaser and the Flanger on our Phaser-Flanger */
static void test_phaser_flanger(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d =
      made_of(M("\"$type\": \"phaser\", \"cutoff\": \"161.01772\", \"depth\": "
                "\"0.7311111\", \"mix\": \"1\", \"order\": \"5\", \"rate\": "
                "\"0.58115196\", \"spread\": \"0.5677779\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.phaser") && pv(d, "mode") == 0 &&
                      pv(d, "stages") == 1 && pv(d, "shape") == 1 &&
                      pv(d, "notches") == 5 && near(pv(d, "freq"), 161.01772) &&
                      near(pv(d, "amount"), 0.7311111 * 80) &&
                      near(pv(d, "rate"), 0.58115196) &&
                      near(pv(d, "phase"), 0.5677779 * 180) &&
                      near(pv(d, "dry/wet"), 100) &&
                      !strcmp(made, "our Phaser-Flanger") && !lines[0],
                  "a Phaser: its order our second-order notches, a triangle "
                  "of 4 octaves at depth 1");
  d = made_of(M("\"$type\": \"flanger\", \"barberpole\": \"true\", \"delay\": "
                "\"0.000921392\", \"feedback\": \"0.4\", \"mix\": \"1\", "
                "\"mod_depth\": \"0\", \"mod_rate\": \"0.16402082\", "
                "\"phase\": \"0\", \"scroll\": \"0.6\", \"spread\": "
                "\"0.5666666\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.phaser") && pv(d, "mode") == 1 &&
                      near(pv(d, "time"), 0.921392) && pv(d, "depth") == 0 &&
                      pv(d, "barberpole") == 1 && pv(d, "scroll mode") == 1 &&
                      near(pv(d, "scroll"), 0.6) &&
                      near(pv(d, "feedback"), 40) &&
                      near(pv(d, "rate"), 0.16402082) && !lines[0],
                  "a barberpole Flanger: its delay our time, shifted, its "
                  "scroll in Hz");
  d = made_of(M("\"$type\": \"flanger\", \"delay\": \"0.05\", \"phase\": "
                "\"0.3\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.phaser") && near(pv(d, "time"), 20) &&
                      strstr(lines, "delay 50.00 ms, depth 2.00 ms: held") &&
                      strstr(lines, "a Flanger's phase: left out"),
                  "a 50 ms flanger held to our 20, its phase reported");
}

/* v4d4: the Reverser as ours */
static void test_reverser(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"reverser\", \"crossfade\": \"0.47222224\", "
        "\"delay_denominator\": \"denominator_16\", \"delay_numerator\": "
        "\"2\", \"delay_time\": \"0.2\", \"mix\": \"0.17762142\", "
        "\"sync_mode\": \"sync\""),
      &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.reverser") && pv(d, "sync") == 1 &&
                      pv(d, "division") == 5 &&
                      near(pv(d, "crossfade"), 47.222224) &&
                      near(pv(d, "dry/wet"), 17.762142) &&
                      !strcmp(made, "our Reverser") && !lines[0],
                  "a synced Reverser: 2/16 our 1/8, its crossfade and mix");
  d = made_of(M("\"$type\": \"reverser\", \"delay_time\": \"0.11317555\", "
                "\"sync_mode\": \"ms\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.reverser") && pv(d, "sync") == 0 &&
                      near(pv(d, "time"), 113.17555),
                  "in ms: 113 ms");
  d = made_of(M("\"$type\": \"reverser\", \"delay_numerator\": \"7\", "
                "\"delay_time\": \"5\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.reverser") && pv(d, "sync") == 0 &&
                      near(pv(d, "time"), 2000) &&
                      strstr(lines, "division (1.75 beats): none of ours") &&
                      strstr(lines, "time of 5000 ms: held to our 10 .. 2000"),
                  "7/16: its ms, held to our 2 s");
  made_bpm = 120;
  d = made_of(M("\"$type\": \"reverser\", \"delay_numerator\": \"5\", "
                "\"delay_denominator\": \"denominator_32\", "
                "\"delay_time\": \"0.5\""),
              &ch, &made);
  made_bpm = 0;
  DAW_TEST_ASSERT(is(d, "daw.reverser") && pv(d, "sync") == 0 &&
                      near(pv(d, "time"), 312.5) &&
                      strstr(lines, "as 312.5 ms at the song's starting"),
                  "5/32 at 120 BPM: 312.5 ms");
}

/* v4d5: the Frequency Shifter as our Shifter */
static void test_freq_shifter(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d =
      made_of(M("\"$type\": \"frequency_shifter\", \"shift\": \"-1131.3733\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.shifter") && pv(d, "mode") == 0 &&
                      near(pv(d, "shift"), -1131.3733) &&
                      pv(d, "dry/wet") == 100 && !strcmp(made, "our Shifter") &&
                      !lines[0],
                  "a Frequency Shifter: 1131 Hz down");
  d = made_of(M("\"$type\": \"frequency_shifter\", \"shift\": \"9000\""), &ch,
              &made);
  DAW_TEST_ASSERT(is(d, "daw.shifter") && near(pv(d, "shift"), 5000) &&
                      strstr(lines, "9000 Hz: held to our 5000"),
                  "9 kHz up: held to our 5000, reported");
}

/* v4d6: the Transient Shaper as ours */
static void test_transient(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"transient_shaper\", \"attack\": \"-0.4644401\", "
        "\"clip\": \"true\", \"pump\": \"0.7866668\", \"sidechain\": "
        "{\"$type\": \"input_slot\", \"id\": \"none\", \"name\": \"Off\"}, "
        "\"speed\": \"1.3552765\", \"sustain\": \"-1\""),
      &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.transient") && near(pv(d, "attack"), -46.44401) &&
                      near(pv(d, "sustain"), -100) &&
                      near(pv(d, "speed"), 1.3552765) &&
                      near(pv(d, "pump"), 78.66668) && pv(d, "clip") == 1 &&
                      !strcmp(made, "our Transient Shaper") && !lines[0],
                  "a Transient Shaper: its attack, sustain, speed, pump, clip");
  d = made_of(M("\"$type\": \"transient_shaper\", \"speed\": \"9\", "
                "\"sidechain\": {\"id\": \"main\"}"),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.transient") && near(pv(d, "speed"), 5) &&
                      strstr(lines, "speed of 9: held to its 0.2 .. 5") &&
                      strstr(lines, "sidechain (main): its own input heard"),
                  "a speed past its range held, a sidechain reported");
}

/* v4d7: the Pitch Shifter as ours */
static void test_pitch_shifter(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE *d = made_of(
      M("\"$type\": \"pitch_shift\", \"algorithm\": \"correlated\", "
        "\"grain_size\": \"0.020000003\", \"jitter\": \"0.033999953\", "
        "\"latency_mode\": \"high\", \"mix\": \"0.16866323\", \"pitch\": "
        "\"-12\""),
      &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.pitchshift") && near(pv(d, "pitch"), -12) &&
                      near(pv(d, "grain"), 20) &&
                      near(pv(d, "jitter"), 3.3999953) &&
                      near(pv(d, "dry/wet"), 16.866323) &&
                      !strcmp(made, "our Pitch Shifter") &&
                      strstr(lines, "correlated grains: plain ones"),
                  "a Pitch Shifter an octave down: its grain, jitter, mix");
  d = made_of(M("\"$type\": \"pitch_shift\", \"pitch\": \"36\", "
                "\"grain_size\": \"1\""),
              &ch, &made);
  DAW_TEST_ASSERT(is(d, "daw.pitchshift") && near(pv(d, "pitch"), 24) &&
                      near(pv(d, "grain"), 200) &&
                      strstr(lines, "36 st, a 1000 ms grain: held to ours"),
                  "past ours: held, reported");
}

/* the macros on them: a bipolar one at 1 pulling a Delay's pan left by
 * half its knob (-1 .. 1: all the way),
 * one at 0.6 on a Filter's cutoff (20 Hz .. 20 kHz in octaves) */
static void test_inner_macros(void) {
  DAW_CHAIN *ch;
  const char *made = "";
  DAW_DEVICE
  *d = made_of(
      "{\"model\": {\"$type\": \"micropass\", \"macros\": "
      "[" MACRO("1", "bipolar") ", " MACRO(
          "0.6", "unipolar") "], \"globals\": "
                             "{\"numModulations\": "
                             "\"2\", "
                             "\"modulations\": [" MOD(
                                 "1", "\"pan\"", "0",
                                 "-0.5") ", " MOD("2", "\"cutoff\"", "1",
                                                  "0.5") "]}, "
                                                         "\"lanes\": "
                                                         "[" PLAIN("{"
                                                                   "\""
                                                                   "in"
                                                                   "st"
                                                                   "an"
                                                                   "ce"
                                                                   "_i"
                                                                   "d"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "1"
                                                                   "\""
                                                                   ", "
                                                                   "\""
                                                                   "st"
                                                                   "at"
                                                                   "e"
                                                                   "\""
                                                                   ": "
                                                                   "{"
                                                                   "\""
                                                                   "mo"
                                                                   "de"
                                                                   "l"
                                                                   "\""
                                                                   ": "
                                                                   "{"
                                                                   "\""
                                                                   "$t"
                                                                   "yp"
                                                                   "e"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "de"
                                                                   "la"
                                                                   "y"
                                                                   "\""
                                                                   ", "
                                                                   "\""
                                                                   "pa"
                                                                   "n"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "0"
                                                                   "\""
                                                                   "}}"
                                                                   "},"
                                                                   " {"
                                                                   "\""
                                                                   "in"
                                                                   "st"
                                                                   "an"
                                                                   "ce"
                                                                   "_i"
                                                                   "d"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "2"
                                                                   "\""
                                                                   ", "
                                                                   "\""
                                                                   "st"
                                                                   "at"
                                                                   "e"
                                                                   "\""
                                                                   ": "
                                                                   "{"
                                                                   "\""
                                                                   "mo"
                                                                   "de"
                                                                   "l"
                                                                   "\""
                                                                   ": "
                                                                   "{"
                                                                   "\""
                                                                   "$t"
                                                                   "yp"
                                                                   "e"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "fi"
                                                                   "lt"
                                                                   "er"
                                                                   "\""
                                                                   ", "
                                                                   "\""
                                                                   "cu"
                                                                   "to"
                                                                   "ff"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "20"
                                                                   "0"
                                                                   "\""
                                                                   ", "
                                                                   "\""
                                                                   "ty"
                                                                   "pe"
                                                                   "\""
                                                                   ": "
                                                                   "\""
                                                                   "lo"
                                                                   "w_"
                                                                   "pa"
                                                                   "ss"
                                                                   "\""
                                                                   "}}"
                                                                   "}") "]}}",
      &ch, &made);
  const DAW_DEVICE *dl = dev(chain(d, 0), 0), *eq = dev(chain(d, 0), 1);
  DAW_DEVICE *rack = NULL;
  const int pan = dl ? daw_param_index(dl->type, "pan") : -1;
  const DAW_MACRO_MAP *m =
      pan >= 0 ? daw_macro_of(proj, dl->id, (uint32_t)pan, &rack) : NULL;
  DAW_TEST_ASSERT(is(dl, "daw.delay") && m && rack == d && near(m->min, 1) &&
                      near(m->max, -1) && near(pv(dl, "pan"), -1),
                  "Ping-Pong on the Delay's pan: half its knob each way, 1 .. "
                  "-1, at 1 -1");
  const int f = eq ? daw_param_index(eq->type, "band1 freq") : -1;
  m = f >= 0 ? daw_macro_of(proj, eq->id, (uint32_t)f, &rack) : NULL;
  const double n0 = log(10.0) / log(1024.0);
  DAW_TEST_ASSERT(is(eq, "daw.eq8") && m && near(m->min, 200) &&
                      fabs(m->max - 20 * pow(1024, n0 + 0.5)) < 0.5 &&
                      fabs(pv(eq, "band1 freq") - 20 * pow(1024, n0 + 0.3)) <
                          0.5,
                  "Hi Cut on the Filter's cutoff: 200 Hz .. %.0f, at 0.6 %.0f",
                  m ? m->max : -1.0, eq ? (double)pv(eq, "band1 freq") : -1.0);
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
    test_bitcrush();
    test_convolver();
    test_multipass();
    test_snap_heap();
    test_macros();
    test_dynamics();
    test_dynamics_macros();
    test_filter();
    test_formant();
    test_delay();
    test_chorus_reverb();
    test_stereo();
    test_inner_macros();
    test_three_band();
    test_carve();
    test_phaser_flanger();
    test_reverser();
    test_freq_shifter();
    test_transient();
    test_pitch_shifter();
    test_nested();
  }
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
