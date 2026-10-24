/* libFuzzer on Kilohearts' plugin states (src/import/khs.c): an FL
 * project's VST3 component state from outside -- the header, the zip in
 * memory, state.json, a container's lanes and snap-ins walked to the
 * bottom. An input starting with '{' is state.json's text itself (the
 * zip's CRC keeps a mutated one from ever reaching the JSON); anything
 * else a whole component state. `tools/fuzz.py khs` builds and runs it
 * (seeds in tools/fuzz/seeds/khs/: `KHS_SEEDS=DIR build/test/khs_test`
 * writes the made ones, the rest are the user's states, small ones). */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "import/khs.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* every value a builder would read, every snap-in, nested ones through */
static double walk(const CTUI_JSON *model) {
  const char *type = daw_khs_str(model, "$type", "");
  const DAW_KHS_MODULE *mod = daw_khs_module(type);
  double sum = daw_khs_num(model, "mix", 0) + daw_khs_bool(model, "on", 0) +
               daw_khs_enabled(model) + (mod ? mod->kind : -1);
  for (size_t l = 0; l < daw_khs_lanes(model); l++) {
    const CTUI_JSON *lane = daw_khs_lane(model, l);
    sum += daw_khs_num(lane, "gain", 1);
    for (size_t i = 0; i < daw_khs_snapins(lane); i++) {
      const CTUI_JSON *proxy, *m = daw_khs_snapin(lane, i, &proxy);
      if (proxy) {
        sum += daw_khs_num(proxy, "mix", 1);
      }
      if (m) {
        sum += walk(m);
      }
    }
  }
  return sum;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_KHS k;
  char err[256];
  int ok;
  if (size && data[0] == '{') {
    char *text = malloc(size + 1);
    if (!text) {
      return 0;
    }
    memcpy(text, data, size);
    text[size] = '\0';
    ok = daw_khs_parse(&k, text, err, sizeof err);
    free(text);
  } else {
    ok = daw_khs_read(&k, data, size, err, sizeof err);
  }
  if (!ok) {
    if (!err[0]) {
      abort(); /* a refusal always says why */
    }
    return 0;
  }
  volatile double sink = walk(k.model);
  (void)sink;
  daw_khs_free(&k);
  return 0;
}
