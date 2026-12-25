/* libFuzzer on Kilohearts' plugin states (src/import/khs/khs.c): an FL
 * project's VST3 component state from outside -- the header, the zip in
 * memory, state.json, a container's lanes and snap-ins walked to the
 * bottom, each module made ours where we have one (khs_build.c). An input
 * starting with '{' is state.json's text itself (the zip's CRC keeps a mutated
 * one from ever reaching the JSON); anything else a whole component state.
 * `tools/fuzz.py khs` builds and runs it (seeds in tools/fuzz/seeds/khs/:
 * `KHS_SEEDS=DIR build/test/khs_test` writes the made ones, the rest are the
 * user's states, small ones). */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/model.h"
#include "import/khs/khs.h"
#include "import/khs/khs_build.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static DAW_CHAIN *chain;
static DAW_PROJECT *proj;
static const DAW_KHS *state;

/* the files' hooks: nothing read, nothing kept (a Convolver's impulse
 * path and its zip's member taken apart all the same) */
static DAW_SAMPLE *no_impulse(void *files, DAW_PROJECT *project,
                              const char *path, int factory, char *err,
                              size_t errlen) {
  (void)files;
  (void)project;
  (void)factory;
  snprintf(err, errlen, "%.32s: not read here", path);

  return NULL;
}

static char *no_keep(void *files, const char *name, const void *data,
                     size_t len) {
  (void)files;
  (void)name;
  (void)data;
  (void)len;

  return NULL;
}

/* every value a builder would read, every snap-in, nested ones through;
 * each built at the end of chain */
static double walk(const CTUI_JSON *model) {
  DAW_KHS_BUILD build = {.name = "fuzz",
                         .p = proj,
                         .state = state,
                         .impulse = no_impulse,
                         .keep = no_keep};
  if (chain) {
    daw_khs_build(&build, chain, model);
  }

  const char *type = daw_khs_str(model, "$type", "");
  const DAW_KHS_MODULE *module = daw_khs_module(type);
  double sum = daw_khs_num(model, "mix", 0) + daw_khs_bool(model, "on", 0) +
               daw_khs_enabled(model) + (module ? module->kind : -1);

  for (size_t count = 0; count < daw_khs_lanes(model); count++) {
    const CTUI_JSON *lane = daw_khs_lane(model, count);
    sum += daw_khs_num(lane, "gain", 1);

    for (size_t i = 0; i < daw_khs_snapins(lane); i++) {
      const CTUI_JSON *proxy;
      const CTUI_JSON *member = daw_khs_snapin(lane, i, &proxy);

      if (proxy) {
        sum += daw_khs_num(proxy, "mix", 1);
      }

      if (member) {
        sum += walk(member);
      }
    }
  }

  return sum;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_KHS khs;
  char err[256];
  int ok;

  if (size && data[0] == '{') {
    char *text = malloc(size + 1);
    if (!text) {
      return 0;
    }

    memcpy(text, data, size);
    text[size] = '\0';
    ok = daw_khs_parse(&khs, text, err, sizeof err);
    free(text);
  }

  else {
    ok = daw_khs_read(&khs, data, size, err, sizeof err);
  }

  if (!ok) {
    if (!err[0]) {
      abort(); /* a refusal always says why */
    }

    return 0;
  }

  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *fuzz_track =
      project ? daw_track_add(project, "fuzz", DAW_TRACK_AUDIO, -1) : NULL;

  chain = fuzz_track ? &fuzz_track->chain : NULL;
  proj = project;
  state = &khs;
  volatile double sink = walk(khs.model);

  (void)sink;
  chain = NULL;
  proj = NULL;
  state = NULL;
  daw_project_free(project);
  daw_khs_free(&khs);

  return 0;
}
