#include "fx.h"

/* µOS's utracker effect registry, its names and parameters only: song.c
 * parses `fx` lines and automation targets against it. The DSP is
 * c-µdsp's and the devices are src/engine/devices.c's; import.c maps a
 * slot onto them. The ranges and defaults are fx.c's, unchanged. */

static const UTRK_PARAM_INFO GAIN_PARAMS[] = {
    {"level", 0, 2000, 1000},
    {"pan", -1000, 1000, 0},
};
static const UTRK_PARAM_INFO SVF_PARAMS[] = {
    {"cutoff", 20, 18000, 1000},
    {"res", 0, 990, 300},
    {"mode", 0, 2, 0},
};
static const UTRK_PARAM_INFO DELAY_PARAMS[] = {
    {"time", 1, UTRK_DELAY_MAX_MS, 250},
    {"feedback", 0, 950, 400},
    {"mix", 0, 1000, 350},
};
static const UTRK_PARAM_INFO CLIP_PARAMS[] = {
    {"drive", 1000, 20000, 3000},
};

static const UTRK_PLUGIN PLUGINS[] = {
    {"gain", 2, GAIN_PARAMS, 0, 0, 0, 0, 0, 0},
    {"svf", 3, SVF_PARAMS, 0, 0, 0, 0, 0, 0},
    {"delay", 3, DELAY_PARAMS, 0, 0, 0, 0, 0, 0},
    {"clip", 1, CLIP_PARAMS, 0, 0, 0, 0, 0, 0},
};

#define COUNT ((uint32_t)(sizeof(PLUGINS) / sizeof(PLUGINS[0])))

uint32_t utrk_fx_count(void) { return COUNT; }

const UTRK_PLUGIN *utrk_fx_at(uint32_t index) {
  return index < COUNT ? &PLUGINS[index] : 0;
}

static int name_eq(const char *a, const char *b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

const UTRK_PLUGIN *utrk_fx_find(const char *name) {
  for (uint32_t i = 0; name && name[0] && i < COUNT; i++) {
    if (name_eq(PLUGINS[i].name, name)) {
      return &PLUGINS[i];
    }
  }
  return 0;
}

int utrk_fx_param_index(const UTRK_PLUGIN *p, const char *name,
                        uint32_t name_len) {
  for (uint32_t i = 0; p && i < p->param_count; i++) {
    const char *pn = p->params[i].name;
    uint32_t k = 0;
    while (pn[k] && k < name_len && pn[k] == name[k]) {
      k++;
    }
    if (k == name_len && pn[k] == '\0') {
      return (int)i;
    }
  }
  return -1;
}

void utrk_fx_set_param(const UTRK_PLUGIN *p, void *inst, uint32_t id,
                       int32_t value) {
  (void)p;
  (void)inst;
  (void)id;
  (void)value;
}
