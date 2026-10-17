#include "missing.h"

#include <string.h>

static size_t missing_size(const DAW_SETUP *s) {
  (void)s;
  return 1;
}

static void missing_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st;
  (void)s;
  (void)data;
}

static void missing_set(void *st, uint32_t index, float value) {
  (void)st;
  (void)index;
  (void)value;
}

/* an effect's block is in place: through as it came */
static void through(void *st, const DAW_PROCESS *p) {
  (void)st;
  (void)p;
}

static void silent(void *st, const DAW_PROCESS *p) {
  (void)st;
  memset(p->io, 0, (size_t)p->frames * 2 * sizeof(float));
}

const DAW_DEVICE_TYPE daw_missing_type = {
    .id = "daw.missing",
    .name = "Missing plugin",
    .role = DAW_ROLE_EFFECT,
    .size = missing_size,
    .init = missing_init,
    .set_param = missing_set,
    .process = through,
};

const DAW_DEVICE_TYPE daw_missing_instrument_type = {
    .id = "daw.missing_instrument",
    .name = "Missing instrument",
    .role = DAW_ROLE_INSTRUMENT,
    .size = missing_size,
    .init = missing_init,
    .set_param = missing_set,
    .process = silent,
};
