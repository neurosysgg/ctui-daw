#include "khs.h"

#include "import/zip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a state.json past this is refused (the corpus' largest: 2.6 MB) */
#define STATE_MAX (64u << 20)

static uint32_t le32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

int daw_khs_read(DAW_KHS *khs, const uint8_t *bytes, size_t byte_len, char *err,
                 size_t errlen) {
  memset(khs, 0, sizeof *khs);
  if (byte_len < 8 || le32(bytes) != 1) {
    snprintf(err, errlen, "not a Kilohearts state");
    return 0;
  }

  const uint32_t len = le32(bytes + 4);
  if (len > byte_len - 8) {
    snprintf(err, errlen, "a state cut short (%u bytes said, %zu there)",
             (unsigned)len, byte_len - 8);
    return 0;
  }

  if (len < 4 || memcmp(bytes + 8, "PK", 2) != 0) {
    /* an older one (seen once: a binary layout, 2065 bytes) */
    snprintf(err, errlen, "an older Kilohearts state (not a zip)");
    return 0;
  }

  DAW_ZIP zip;
  if (!daw_zip_open_mem(&zip, bytes + 8, len, err, errlen)) {
    return 0;
  }

  const DAW_ZIP_ENTRY *entry = daw_zip_find(&zip, "state.json");
  size_t tn = 0;
  char *text =
      entry ? daw_zip_read(&zip, entry, STATE_MAX, &tn, err, errlen) : NULL;

  if (!entry) {
    snprintf(err, errlen, "no state.json in its zip");
  }

  daw_zip_close(&zip);
  if (!text) {
    return 0;
  }

  if (strlen(text) != tn) {
    snprintf(err, errlen, "state.json: a NUL inside");
    free(text);
    return 0;
  }

  const int ok = daw_khs_parse(khs, text, err, errlen);
  free(text);

  if (ok) {
    khs->zip = bytes + 8;
    khs->zip_len = len;
  }

  return ok;
}

int daw_khs_parse(DAW_KHS *khs, const char *text, char *err, size_t errlen) {
  memset(khs, 0, sizeof *khs);
  char jerr[160];

  khs->root = ctui_json_parse(text, jerr, sizeof jerr);
  if (!khs->root) {
    snprintf(err, errlen, "state.json: %s", jerr);
    return 0;
  }

  const CTUI_JSON *model = ctui_json_get(khs->root, "model");
  if (!model || model->type != CTUI_JSON_OBJECT) {
    snprintf(err, errlen, "state.json: no model");
    daw_khs_free(khs);
    return 0;
  }

  khs->model = model;
  khs->type = daw_khs_str(model, "$type", "");
  return 1;
}

char *daw_khs_member(const DAW_KHS *khs, const char *name, uint64_t max,
                     size_t *len, char *err, size_t errlen) {
  DAW_ZIP zip;
  if (!khs->zip) {
    snprintf(err, errlen, "%s: no zip to take it from", name);
    return NULL;
  }

  if (!daw_zip_open_mem(&zip, khs->zip, khs->zip_len, err, errlen)) {
    return NULL;
  }

  const DAW_ZIP_ENTRY *entry = daw_zip_find(&zip, name);
  char *out = entry ? daw_zip_read(&zip, entry, max, len, err, errlen) : NULL;

  if (!entry) {
    snprintf(err, errlen, "%s: not in the state's zip", name);
  }

  daw_zip_close(&zip);
  return out;
}

void daw_khs_free(DAW_KHS *khs) {
  ctui_json_free(khs->root);
  memset(khs, 0, sizeof *khs);
}

double daw_khs_num(const CTUI_JSON *object, const char *key, double fallback) {
  const CTUI_JSON *value = ctui_json_get(object, key);
  if (value && value->type == CTUI_JSON_NUMBER) {
    return isfinite(value->number) ? value->number : fallback;
  }

  if (!value || value->type != CTUI_JSON_STRING || !value->string[0]) {
    return fallback;
  }

  char *end;
  const double x = strtod(value->string, &end);
  return *end == '\0' && isfinite(x) ? x : fallback;
}

int daw_khs_bool(const CTUI_JSON *object, const char *key, int fallback) {
  const CTUI_JSON *value = ctui_json_get(object, key);
  if (value && value->type == CTUI_JSON_BOOL) {
    return value->boolean;
  }

  const char *string =
      value && value->type == CTUI_JSON_STRING ? value->string : "";
  return strcmp(string, "true") == 0    ? 1
         : strcmp(string, "false") == 0 ? 0
                                        : fallback;
}

const char *daw_khs_str(const CTUI_JSON *object, const char *key,
                        const char *fallback) {
  return ctui_json_str(ctui_json_get(object, key), fallback);
}

int daw_khs_enabled(const CTUI_JSON *model) {
  return daw_khs_bool(ctui_json_get(model, "defaults"), "enabled", 1);
}

/* the modules seen in the corpus' projects (top level and snapped in);
 * equalizer's name is a guess (it's only ever snapped in) */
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

/* `object`'s member key if it's an array, else NULL */
static const CTUI_JSON *array(const CTUI_JSON *object, const char *key) {
  const CTUI_JSON *value = ctui_json_get(object, key);
  return value && value->type == CTUI_JSON_ARRAY ? value : NULL;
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
  const CTUI_JSON *array = snapins(lane);
  return array ? (size_t)array->count : 0;
}

const CTUI_JSON *daw_khs_snapin_entry(const CTUI_JSON *lane, size_t i) {
  const CTUI_JSON *array = snapins(lane);
  return array && i < (size_t)array->count ? &array->items[i] : NULL;
}

/* a state's model, NULL none */
static const CTUI_JSON *model_of(const CTUI_JSON *state) {
  const CTUI_JSON *model = ctui_json_get(state, "model");
  return model && model->type == CTUI_JSON_OBJECT ? model : NULL;
}

const CTUI_JSON *daw_khs_snapin(const CTUI_JSON *lane, size_t i,
                                const CTUI_JSON **proxy) {
  const CTUI_JSON *array = snapins(lane);
  *proxy = NULL;

  if (!array || i >= (size_t)array->count) {
    return NULL;
  }

  const CTUI_JSON *state = ctui_json_get(&array->items[i], "state");
  const CTUI_JSON *module = model_of(state);

  if (module) {
    return module;
  }

  module = model_of(ctui_json_get(state, "main"));
  *proxy = module ? model_of(ctui_json_get(state, "proxy")) : NULL;
  return module;
}
