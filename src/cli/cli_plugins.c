#define _GNU_SOURCE

#include "cli_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "engine/bridge.h"
#include "engine/stream.h"
#include "import/project.h"
#include "io/driver.h"
#include "io/plugins/plugins.h"
#include "io/plugins/vst3_bundle.h"
#include "io/plugins/vst3dev.h"
#include "io/plugins/vst3host.h"
#include "io/plugins/vst3scan.h"

/* plugins: the VST3s there are, one tried offline or its editor */

static double secs(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)now.tv_sec + now.tv_nsec / 1e9;
}

/* a class through the bridge, offline: 2 s of 1024-frame blocks -- an
 * instrument a C4 for the first second, an effect a sweep at -12 dBFS, a
 * MIDI effect the C4 (m8b: the notes it sends counted) -- and what came
 * out */
static int try_plugin(const DAW_VST3_BUNDLE *bundle,
                      const DAW_VST3_CLASS *class_info, const char *helper) {
  DAW_DEVICE_TYPE *type = daw_vst3_type_new(bundle, class_info);
  if (!type) {
    fprintf(stderr, "ctui-daw: %s: %s\n", class_info->name,
            class_info->error ? class_info->error : "out of memory");
    return 1;
  }

  DAW_VST3_HOST other_host = {.offline = 1};
  snprintf(other_host.helper, sizeof other_host.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &other_host};
  const uint32_t rate = 48000;
  const uint32_t block = 1024;
  const uint32_t blocks = 2 * rate / block;
  DAW_SETUP setup = {rate, DAW_MAX_BLOCK, &host, type, NULL, NULL};
  void *state = calloc(1, type->size(&setup));
  double t0 = secs();
  type->init(state, &setup, NULL);
  double load = secs() - t0;
  DAW_BRIDGE *bridge = daw_bridge_of(state);

  if (!bridge) {
    fprintf(stderr, "ctui-daw: %s: %s\n", class_info->name, other_host.error);
    free(state);
    daw_vst3_type_free(type);

    return 1;
  }

  /* its own patch as it loads (ParameterInfo's defaults aren't it),
   * read back and sent again, every parameter: as a project's device
   * will be */
  float *plain = calloc(type->n_params ? type->n_params : 1, sizeof(float));
  int back = plain && daw_vst3_bridge_get_params(bridge, type, plain);

  for (uint32_t i = 0; back && i < type->n_params; i++) {
    type->set_param(state, i, plain[i]);
  }

  free(plain);
  printf("%s: loaded in %.0f ms; %u in / %u out buses (", class_info->name,
         load * 1e3, bridge->shm->n_in, bridge->shm->n_out);

  for (uint32_t k = 0; k < bridge->shm->n_in; k++) {
    printf("%s%u", k ? " " : "in ", bridge->shm->in_ch[k]);
  }

  for (uint32_t k = 0; k < bridge->shm->n_out; k++) {
    printf("%s%u", k ? " " : (bridge->shm->n_in ? ", out " : "out "),
           bridge->shm->out_ch[k]);
  }

  printf(" channels), latency %u, tail %u; %u parameters %s\n",
         type->latency(state), type->tail(state), type->n_params,
         back ? "read back and sent" : "not read back");
  static float io[DAW_MAX_BLOCK * 2];
  double worst = 0;
  double sum = 0;
  double peak = 0;
  double sq = 0;
  DAW_TRANSPORT transport = {rate, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};
  double phase = 0;
  const int midi = type->role == DAW_ROLE_MIDI;
  uint32_t notes_out = 0;

  for (uint32_t k = 0; k < blocks; k++) {
    DAW_NOTE_AT note_at[1] = {{0, {k == 0 ? 1 : 0, 60, 0.8f, 0}}};
    uint32_t number = (type->role == DAW_ROLE_INSTRUMENT || midi) &&
                      (k == 0 || k == rate / block);
    static DAW_NOTE_AT got[DAW_BRIDGE_NOTES];
    DAW_NOTES out = {got, 0, DAW_BRIDGE_NOTES};

    for (uint32_t i = 0; i < block; i++) {
      /* a sweep 100 Hz .. 10 kHz over the two seconds */
      double f = 100 * pow(100, (double)(k * block + i) / (blocks * block));
      phase += 2 * M_PI * f / rate;
      io[i * 2] = io[i * 2 + 1] =
          type->role == DAW_ROLE_INSTRUMENT ? 0 : 0.25f * (float)sin(phase);
    }

    transport.frame = (int64_t)k * block;
    transport.beat = transport.frame * 2.0 / rate;
    DAW_PROCESS proc = {io, block, note_at, number, NULL, 0, &transport, NULL,
                        0,  NULL,  0,       NULL,   NULL, 0, NULL};

    proc.io = midi ? NULL : io;
    proc.notes_out = midi ? &out : NULL;
    double b0 = secs();

    type->process(state, &proc);
    notes_out += out.n;
    double took = secs() - b0;

    sum += took;
    worst = took > worst ? took : worst;

    for (uint32_t i = 0; !midi && i < block * 2; i++) {
      double x = fabs(io[i]);
      peak = x > peak ? x : peak;
      sq += x * x;
    }
  }

  printf("  %u blocks of %u: %.3f ms each, %.3f at most (the block is %.1f "
         "ms); %u late%s\n",
         blocks, block, sum / blocks * 1e3, worst * 1e3, block * 1e3 / rate,
         bridge->late, bridge->dead ? ", its helper gone" : "");
  if (midi) {
    printf("  %u notes sent on\n", notes_out);
  }

  else {
    printf("  peak %.1f dBFS, RMS %.1f dBFS\n",
           peak > 0 ? 20 * log10(peak) : -INFINITY,
           sq > 0 ? 10 * log10(sq / (blocks * block * 2)) : -INFINITY);
  }

  void *blob = NULL;
  size_t len = 0;
  double s0 = secs();

  if (daw_vst3_bridge_get_state(bridge, &blob, &len)) {
    printf("  its state: %zu bytes in %.2f ms\n", len, (secs() - s0) * 1e3);
  }

  free(blob);
  /* every parameter's text once (the panel's, the lanes'): one round
   * trip each */
  char text[64];

  s0 = secs();
  for (uint32_t i = 0; i < type->n_params; i++) {
    daw_vst3_bridge_text(bridge, type, i, 0.5f, text, sizeof text);
  }

  if (type->n_params) {
    printf("  its texts: %.3f ms each\n", (secs() - s0) * 1e3 / type->n_params);
  }

  type->fini(state);
  free(state);
  daw_vst3_type_free(type);

  return 0;
}

/* a class's own editor in its window (d6d) until it's closed or secs
 * have gone, its size and what its helper told */
static int editor_plugin(const DAW_VST3_BUNDLE *bundle,
                         const DAW_VST3_CLASS *class_info, const char *helper,
                         double secs_max) {
  DAW_DEVICE_TYPE *type = daw_vst3_type_new(bundle, class_info);
  if (!type) {
    fprintf(stderr, "ctui-daw: %s: %s\n", class_info->name,
            class_info->error ? class_info->error : "out of memory");
    return 1;
  }

  DAW_VST3_HOST other_host = {.offline = 1};
  snprintf(other_host.helper, sizeof other_host.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &other_host};
  DAW_SETUP setup = {48000, DAW_MAX_BLOCK, &host, type, NULL, NULL};
  void *state = calloc(1, type->size(&setup));
  type->init(state, &setup, NULL);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  char err[256];
  int w = 0;
  int h = 0;
  int rc = 1;
  uint32_t win = 0;
  double t0 = secs();

  if (!bridge) {
    fprintf(stderr, "ctui-daw: %s: %s\n", class_info->name, other_host.error);
  }

  else if (!daw_vst3_bridge_editor(bridge, 1, class_info->name, &w, &h, &win,
                                   err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s: no editor: %s\n", class_info->name, err);
  }

  else {
    printf("%s: its editor shown in %.0f ms, %d x %d (X window 0x%x)\n",
           class_info->name, (secs() - t0) * 1e3, w, h, win);
    fflush(stdout);
    rc = 0;

    while (secs() - t0 < secs_max && daw_vst3_bridge_editor_shown(bridge)) {
      DAW_VST3_EVENT events[16];
      int count = daw_vst3_bridge_events(bridge, events, 16);

      for (int k = 0; k < count; k++) {
        printf("  told: %u (id %u, %g)\n", events[k].kind, events[k].id,
               events[k].value);
      }

      if (bridge->dead || daw_vst3_bridge_pid(bridge) <= 0) {
        break;
      }

      nanosleep(&(struct timespec){0, 50000000}, NULL);
    }

    printf("  %s after %.1f s\n",
           daw_vst3_bridge_editor_shown(bridge) ? "closed"
                                                : "closed by its window",
           secs() - t0);
  }

  type->fini(state);
  free(state);
  daw_vst3_type_free(type);

  return rc;
}

/* the VST3 plugins found, each bundle scanned by the helper unless the
 * cache has it as it is (--rescan: none from the cache); --try one,
 * --editor one's editor */
int daw_cli_cmd_plugins(int argc, char **argv) {
  int rescan = argc == 1 && strcmp(argv[0], "--rescan") == 0;
  const char *try = argc == 2 && strcmp(argv[0], "--try") == 0 ? argv[1] : NULL;
  const char *edit =
      (argc == 2 || argc == 3) && strcmp(argv[0], "--editor") == 0 ? argv[1]
                                                                   : NULL;
  double edit_secs = 600;

  if (argc == 3 && edit &&
      !daw_cli_number("--editor", argv[2], 1, 86400, &edit_secs)) {
    return 2;
  }

  if (edit) {
    try = edit;
  }

  if ((argc == 1 && !rescan) || (argc == 2 && !try) || (argc == 3 && !edit) ||
      argc > 3) {
    daw_cli_usage();
    return 2;
  }

  char helper[4096];
  char cache[4096];

  if (!daw_vst3_helper_path(helper, sizeof helper)) {
    fprintf(stderr, "ctui-daw: no ctui-daw-vst3 beside ctui-daw "
                    "($CTUI_DAW_VST3 names another)\n");
    return 1;
  }

  DAW_VST3_SCAN_OPTS opts = {.helper = helper};
  if (daw_vst3_cache_path(cache, sizeof cache)) {
    opts.cache = cache;
    if (rescan) {
      unlink(cache);
    }
  }

  char **dirs = daw_vst3_search_paths();
  char **bundles = daw_vst3_find((const char *const *)dirs);
  DAW_VST3_PLUGINS plugins;
  uint32_t scanned = 0;
  int ok = daw_vst3_scan_bundles(&plugins, (const char *const *)bundles, &opts,
                                 &scanned);

  if (try) {
    int rc = 1;
    int found = 0;

    for (uint32_t i = 0; ok && i < plugins.n && !found; i++) {
      for (uint32_t k = 0; k < plugins.bundles[i].n_classes && !found; k++) {
        const DAW_VST3_CLASS *class_info = &plugins.bundles[i].classes[k];
        if (strcmp(class_info->cid, try) == 0 ||
            strcasecmp(class_info->name, try) == 0) {
          found = 1;
          rc = edit ? editor_plugin(&plugins.bundles[i], class_info, helper,
                                    edit_secs)
                    : try_plugin(&plugins.bundles[i], class_info, helper);
        }
      }
    }

    if (!found) {
      fprintf(stderr, "ctui-daw: no plugin %s\n", try);
    }

    daw_vst3_plugins_free(&plugins);
    daw_vst3_list_free(bundles);
    daw_vst3_list_free(dirs);

    return rc;
  }

  for (uint32_t i = 0; ok && i < plugins.n; i++) {
    const DAW_VST3_BUNDLE *bundle = &plugins.bundles[i];
    printf("%s%s%s\n", bundle->path, bundle->error ? ": " : "",
           bundle->error ? bundle->error : "");

    for (uint32_t k = 0; k < bundle->n_classes; k++) {
      const DAW_VST3_CLASS *class_info = &bundle->classes[k];
      if (class_info->error) {
        printf("  %s: %s\n", class_info->name, class_info->error);
        continue;
      }

      /* a class without a vendor of its own has the factory's (Serum 2) */
      printf("  %s (%s, %s) -- %s, %u parameters, %u in / %u out",
             class_info->name,
             class_info->instrument               ? "instrument"
             : daw_vst3_class_note_fx(class_info) ? "MIDI effect"
                                                  : "effect",
             class_info->vendor && *class_info->vendor ? class_info->vendor
             : bundle->vendor                          ? bundle->vendor
                                                       : "",
             class_info->sub, class_info->n_params, class_info->n_inputs,
             class_info->n_outputs);
      /* its IMidiMapping (channel 1's): the controllers it takes */
      uint32_t ccs = 0;
      int wheel = 0;
      int bend = 0;
      int pressure = 0;

      for (uint32_t count = 0; count < class_info->n_midi; count++) {
        if (class_info->midi[count].channel == 0) {
          ccs += class_info->midi[count].controller < 128;
          wheel |= class_info->midi[count].controller == 1;
          bend |= class_info->midi[count].controller == DAW_CTL_BEND;
          pressure |= class_info->midi[count].controller == DAW_CTL_PRESSURE;
        }
      }

      if (class_info->n_midi) {
        printf("; MIDI: %u CCs%s%s%s", ccs, wheel ? ", the wheel" : "",
               bend ? ", bend" : "", pressure ? ", pressure" : "");
      }

      printf("\n");
    }
  }

  fprintf(stderr, "%u bundles, %u scanned now%s%s\n", ok ? plugins.n : 0,
          scanned, opts.cache ? ", the rest from " : "",
          opts.cache ? opts.cache : "");
  daw_vst3_plugins_free(&plugins);
  daw_vst3_list_free(bundles);
  daw_vst3_list_free(dirs);

  return ok ? 0 : 1;
}
