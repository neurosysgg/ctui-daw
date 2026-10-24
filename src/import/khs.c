#include "khs.h"

#include "zip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a state.json past this is refused (the user's largest: 2.6 MB) */
#define STATE_MAX (64u << 20)

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

int daw_khs_read(DAW_KHS *k, const uint8_t *p, size_t n, char *err,
                 size_t errlen) {
  memset(k, 0, sizeof *k);
  if (n < 8 || le32(p) != 1) {
    snprintf(err, errlen, "not a Kilohearts state");
    return 0;
  }
  const uint32_t len = le32(p + 4);
  if (len > n - 8) {
    snprintf(err, errlen, "a state cut short (%u bytes said, %zu there)",
             (unsigned)len, n - 8);
    return 0;
  }
  if (len < 4 || memcmp(p + 8, "PK", 2) != 0) {
    /* an older one (seen once: a binary layout, 2065 bytes) */
    snprintf(err, errlen, "an older Kilohearts state (not a zip)");
    return 0;
  }
  DAW_ZIP z;
  if (!daw_zip_open_mem(&z, p + 8, len, err, errlen)) {
    return 0;
  }
  const DAW_ZIP_ENTRY *e = daw_zip_find(&z, "state.json");
  size_t tn = 0;
  char *text = e ? daw_zip_read(&z, e, STATE_MAX, &tn, err, errlen) : NULL;
  if (!e) {
    snprintf(err, errlen, "no state.json in its zip");
  }
  daw_zip_close(&z);
  if (!text) {
    return 0;
  }
  if (strlen(text) != tn) {
    snprintf(err, errlen, "state.json: a NUL inside");
    free(text);
    return 0;
  }
  const int ok = daw_khs_parse(k, text, err, errlen);
  free(text);
  if (ok) {
    k->zip = p + 8;
    k->zip_len = len;
  }
  return ok;
}

int daw_khs_parse(DAW_KHS *k, const char *text, char *err, size_t errlen) {
  memset(k, 0, sizeof *k);
  char jerr[160];
  k->root = ctui_json_parse(text, jerr, sizeof jerr);
  if (!k->root) {
    snprintf(err, errlen, "state.json: %s", jerr);
    return 0;
  }
  const CTUI_JSON *m = ctui_json_get(k->root, "model");
  if (!m || m->type != CTUI_JSON_OBJECT) {
    snprintf(err, errlen, "state.json: no model");
    daw_khs_free(k);
    return 0;
  }
  k->model = m;
  k->type = daw_khs_str(m, "$type", "");
  return 1;
}

char *daw_khs_member(const DAW_KHS *k, const char *name, uint64_t max,
                     size_t *n, char *err, size_t errlen) {
  DAW_ZIP z;
  if (!k->zip) {
    snprintf(err, errlen, "%s: no zip to take it from", name);
    return NULL;
  }
  if (!daw_zip_open_mem(&z, k->zip, k->zip_len, err, errlen)) {
    return NULL;
  }
  const DAW_ZIP_ENTRY *e = daw_zip_find(&z, name);
  char *out = e ? daw_zip_read(&z, e, max, n, err, errlen) : NULL;
  if (!e) {
    snprintf(err, errlen, "%s: not in the state's zip", name);
  }
  daw_zip_close(&z);
  return out;
}

void daw_khs_free(DAW_KHS *k) {
  ctui_json_free(k->root);
  memset(k, 0, sizeof *k);
}

double daw_khs_num(const CTUI_JSON *o, const char *key, double fallback) {
  const CTUI_JSON *v = ctui_json_get(o, key);
  if (v && v->type == CTUI_JSON_NUMBER) {
    return isfinite(v->number) ? v->number : fallback;
  }
  if (!v || v->type != CTUI_JSON_STRING || !v->string[0]) {
    return fallback;
  }
  char *end;
  const double x = strtod(v->string, &end);
  return *end == '\0' && isfinite(x) ? x : fallback;
}

int daw_khs_bool(const CTUI_JSON *o, const char *key, int fallback) {
  const CTUI_JSON *v = ctui_json_get(o, key);
  if (v && v->type == CTUI_JSON_BOOL) {
    return v->boolean;
  }
  const char *s = v && v->type == CTUI_JSON_STRING ? v->string : "";
  return strcmp(s, "true") == 0 ? 1 : strcmp(s, "false") == 0 ? 0 : fallback;
}

const char *daw_khs_str(const CTUI_JSON *o, const char *key,
                        const char *fallback) {
  return ctui_json_str(ctui_json_get(o, key), fallback);
}

int daw_khs_enabled(const CTUI_JSON *model) {
  return daw_khs_bool(ctui_json_get(model, "defaults"), "enabled", 1);
}

/* the modules seen in the user's projects (top level and snapped in);
 * graphic_eq's and equalizer's names are guesses (they're only ever
 * snapped in) */
static const DAW_KHS_MODULE MODULES[] = {
    {"bitcrush", "Bitcrush", DAW_KHS_EFFECT},
    {"chorus", "Chorus", DAW_KHS_EFFECT},
    {"clipper", "Clipper", DAW_KHS_EFFECT},
    {"comb_filter", "Comb Filter", DAW_KHS_EFFECT},
    {"compactor", "Compactor", DAW_KHS_EFFECT},
    {"convolver", "Convolver", DAW_KHS_EFFECT},
    {"delay", "Delay", DAW_KHS_EFFECT},
    {"disperser", "Disperser", DAW_KHS_EFFECT},
    {"distortion", "Distortion", DAW_KHS_EFFECT},
    {"dynamics", "Dynamics", DAW_KHS_EFFECT},
    {"equalizer", "Slice EQ", DAW_KHS_EFFECT},
    {"faturator", "Faturator", DAW_KHS_EFFECT},
    {"filter", "Filter", DAW_KHS_EFFECT},
    {"flanger", "Flanger", DAW_KHS_EFFECT},
    {"frequency_shifter", "Frequency Shifter", DAW_KHS_EFFECT},
    {"gain", "Gain", DAW_KHS_EFFECT},
    {"graphic_eq", "Carve EQ", DAW_KHS_EFFECT},
    {"limiter", "Limiter", DAW_KHS_EFFECT},
    {"micropass", "Snap Heap", DAW_KHS_CONTAINER},
    {"multipass", "Multipass", DAW_KHS_CONTAINER},
    {"phase_distortion", "Phase Distortion", DAW_KHS_EFFECT},
    {"phase_plant", "Phase Plant", DAW_KHS_INSTRUMENT},
    {"phaser", "Phaser", DAW_KHS_EFFECT},
    {"pitch_shift", "Pitch Shifter", DAW_KHS_EFFECT},
    {"quick_eq", "3-Band EQ", DAW_KHS_EFFECT},
    {"resonator", "Resonator", DAW_KHS_EFFECT},
    {"reverb", "Reverb", DAW_KHS_EFFECT},
    {"reverser", "Reverser", DAW_KHS_EFFECT},
    {"shaper", "Shaper", DAW_KHS_EFFECT},
    {"stereo", "Stereo", DAW_KHS_EFFECT},
    {"trance_gate", "Trance Gate", DAW_KHS_EFFECT},
    {"transient_shaper", "Transient Shaper", DAW_KHS_EFFECT},
    {"unison", "Ensemble", DAW_KHS_EFFECT},
    {"vocal_filter", "Formant Filter", DAW_KHS_EFFECT},
    {"waveshaper", "Shaper Table", DAW_KHS_EFFECT},
};

const DAW_KHS_MODULE *daw_khs_module(const char *type) {
  for (size_t i = 0; type && i < sizeof MODULES / sizeof *MODULES; i++) {
    if (strcmp(MODULES[i].type, type) == 0) {
      return &MODULES[i];
    }
  }
  return NULL;
}

/* o's member key if it's an array, else NULL */
static const CTUI_JSON *array(const CTUI_JSON *o, const char *key) {
  const CTUI_JSON *v = ctui_json_get(o, key);
  return v && v->type == CTUI_JSON_ARRAY ? v : NULL;
}

size_t daw_khs_lanes(const CTUI_JSON *model) {
  const CTUI_JSON *a = array(model, "lanes");
  return a ? (size_t)a->count : 0;
}

const CTUI_JSON *daw_khs_lane(const CTUI_JSON *model, size_t i) {
  const CTUI_JSON *a = array(model, "lanes");
  return a && i < (size_t)a->count ? &a->items[i] : NULL;
}

/* a lane's snap-ins: {snapins: {$type: snapin_list, snapins: [...]}} */
static const CTUI_JSON *snapins(const CTUI_JSON *lane) {
  return array(ctui_json_get(lane, "snapins"), "snapins");
}

size_t daw_khs_snapins(const CTUI_JSON *lane) {
  const CTUI_JSON *a = snapins(lane);
  return a ? (size_t)a->count : 0;
}

const CTUI_JSON *daw_khs_snapin_entry(const CTUI_JSON *lane, size_t i) {
  const CTUI_JSON *a = snapins(lane);
  return a && i < (size_t)a->count ? &a->items[i] : NULL;
}

/* a state's model, NULL none */
static const CTUI_JSON *model_of(const CTUI_JSON *state) {
  const CTUI_JSON *m = ctui_json_get(state, "model");
  return m && m->type == CTUI_JSON_OBJECT ? m : NULL;
}

const CTUI_JSON *daw_khs_snapin(const CTUI_JSON *lane, size_t i,
                                const CTUI_JSON **proxy) {
  const CTUI_JSON *a = snapins(lane);
  *proxy = NULL;
  if (!a || i >= (size_t)a->count) {
    return NULL;
  }
  const CTUI_JSON *st = ctui_json_get(&a->items[i], "state");
  const CTUI_JSON *m = model_of(st);
  if (m) {
    return m;
  }
  m = model_of(ctui_json_get(st, "main"));
  *proxy = m ? model_of(ctui_json_get(st, "proxy")) : NULL;
  return m;
}
