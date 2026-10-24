/* Kilohearts' plugin states (import/khs.h; ctui-wm's notes/vst-replace.md
 * v2): states made here -- a u32 1, a u32 length, a zip (stored or
 * deflated) holding state.json -- read; their values as Kilohearts
 * writes them (strings) and as JSON's own; the module table; a Snap Heap's
 * lanes and snap-ins, a Multipass nested in it through its proxy, one
 * broken; every way a state can be wrong; every truncation of one read
 * without a fault. */

#define _DEFAULT_SOURCE

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "import/khs.h"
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

/* the fuzzer's seeds (tools/fuzz/seeds/khs/): KHS_SEEDS=DIR writes them */
static void seeds(const char *to) {
  static const char *const json[] = {LIMITER, HEAP};
  static const char *const names[] = {"made-limiter", "made-heap"};
  for (int i = 0; i < 2; i++) {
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
  }
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
