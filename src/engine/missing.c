#include "missing.h"

#include <string.h>

static size_t missing_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}

static void missing_init(void *state, const DAW_SETUP *setup,
                         const void *data) {
  (void)state;
  (void)setup;
  (void)data;
}

static void missing_set(void *state, uint32_t index, float value) {
  (void)state;
  (void)index;
  (void)value;
}

/* an effect's block is in place: through as it came */
static void through(void *state, const DAW_PROCESS *proc) {
  (void)state;
  (void)proc;
}

static void silent(void *state, const DAW_PROCESS *proc) {
  (void)state;
  memset(proc->io, 0, (size_t)proc->frames * 2 * sizeof(float));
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
