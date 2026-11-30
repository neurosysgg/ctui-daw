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
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + t.tv_nsec / 1e9;
}

/* a class through the bridge, offline: 2 s of 1024-frame blocks -- an
 * instrument a C4 for the first second, an effect a sweep at -12 dBFS, a
 * MIDI effect the C4 (m8b: the notes it sends counted) -- and what came
 * out */
static int try_plugin(const DAW_VST3_BUNDLE *b, const DAW_VST3_CLASS *c,
                      const char *helper) {
  DAW_DEVICE_TYPE *t = daw_vst3_type_new(b, c);
  if (!t) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name,
            c->error ? c->error : "out of memory");
    return 1;
  }
  DAW_VST3_HOST vh = {.offline = 1};
  snprintf(vh.helper, sizeof vh.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &vh};
  const uint32_t rate = 48000, block = 1024, blocks = 2 * rate / block;
  DAW_SETUP su = {rate, DAW_MAX_BLOCK, &host, t, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  double t0 = secs();
  t->init(st, &su, NULL);
  double load = secs() - t0;
  DAW_BRIDGE *br = daw_bridge_of(st);
  if (!br) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name, vh.error);
    free(st);
    daw_vst3_type_free(t);
    return 1;
  }
  /* its own patch as it loads (ParameterInfo's defaults aren't it),
   * read back and sent again, every parameter: as a project's device
   * will be */
  float *plain = calloc(t->n_params ? t->n_params : 1, sizeof(float));
  int back = plain && daw_vst3_bridge_get_params(br, t, plain);
  for (uint32_t i = 0; back && i < t->n_params; i++) {
    t->set_param(st, i, plain[i]);
  }
  free(plain);
  printf("%s: loaded in %.0f ms; %u in / %u out buses (", c->name, load * 1e3,
         br->shm->n_in, br->shm->n_out);
  for (uint32_t k = 0; k < br->shm->n_in; k++) {
    printf("%s%u", k ? " " : "in ", br->shm->in_ch[k]);
  }
  for (uint32_t k = 0; k < br->shm->n_out; k++) {
    printf("%s%u", k ? " " : (br->shm->n_in ? ", out " : "out "),
           br->shm->out_ch[k]);
  }
  printf(" channels), latency %u, tail %u; %u parameters %s\n", t->latency(st),
         t->tail(st), t->n_params,
         back ? "read back and sent" : "not read back");
  static float io[DAW_MAX_BLOCK * 2];
  double worst = 0, sum = 0, peak = 0, sq = 0;
  DAW_TRANSPORT tr = {rate, 1, 0, 0.0, 120.0, 4, 0, 0,
                      0,    0, 4, 0.0, NULL,  0, 0};
  double phase = 0;
  const int midi = t->role == DAW_ROLE_MIDI;
  uint32_t notes_out = 0;
  for (uint32_t k = 0; k < blocks; k++) {
    DAW_NOTE_AT n[1] = {{0, {k == 0 ? 1 : 0, 60, 0.8f, 0}}};
    uint32_t nn = (t->role == DAW_ROLE_INSTRUMENT || midi) &&
                  (k == 0 || k == rate / block);
    static DAW_NOTE_AT got[DAW_BRIDGE_NOTES];
    DAW_NOTES out = {got, 0, DAW_BRIDGE_NOTES};
    for (uint32_t i = 0; i < block; i++) {
      /* a sweep 100 Hz .. 10 kHz over the two seconds */
      double f = 100 * pow(100, (double)(k * block + i) / (blocks * block));
      phase += 2 * M_PI * f / rate;
      io[i * 2] = io[i * 2 + 1] =
          t->role == DAW_ROLE_INSTRUMENT ? 0 : 0.25f * (float)sin(phase);
    }
    tr.frame = (int64_t)k * block;
    tr.beat = tr.frame * 2.0 / rate;
    DAW_PROCESS p = {io, block, n, nn,   NULL, 0, &tr, NULL,
                     0,  NULL,  0, NULL, NULL, 0, NULL};
    p.io = midi ? NULL : io;
    p.notes_out = midi ? &out : NULL;
    double b0 = secs();
    t->process(st, &p);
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
         br->late, br->dead ? ", its helper gone" : "");
  if (midi) {
    printf("  %u notes sent on\n", notes_out);
  } else {
    printf("  peak %.1f dBFS, RMS %.1f dBFS\n",
           peak > 0 ? 20 * log10(peak) : -INFINITY,
           sq > 0 ? 10 * log10(sq / (blocks * block * 2)) : -INFINITY);
  }
  void *blob = NULL;
  size_t len = 0;
  double s0 = secs();
  if (daw_vst3_bridge_get_state(br, &blob, &len)) {
    printf("  its state: %zu bytes in %.2f ms\n", len, (secs() - s0) * 1e3);
  }
  free(blob);
  /* every parameter's text once (the panel's, the lanes'): one round
   * trip each */
  char text[64];
  s0 = secs();
  for (uint32_t i = 0; i < t->n_params; i++) {
    daw_vst3_bridge_text(br, t, i, 0.5f, text, sizeof text);
  }
  if (t->n_params) {
    printf("  its texts: %.3f ms each\n", (secs() - s0) * 1e3 / t->n_params);
  }
  t->fini(st);
  free(st);
  daw_vst3_type_free(t);
  return 0;
}

/* a class's own editor in its window (d6d) until it's closed or secs
 * have gone, its size and what its helper told */
static int editor_plugin(const DAW_VST3_BUNDLE *b, const DAW_VST3_CLASS *c,
                         const char *helper, double secs_max) {
  DAW_DEVICE_TYPE *t = daw_vst3_type_new(b, c);
  if (!t) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name,
            c->error ? c->error : "out of memory");
    return 1;
  }
  DAW_VST3_HOST vh = {.offline = 1};
  snprintf(vh.helper, sizeof vh.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &vh};
  DAW_SETUP su = {48000, DAW_MAX_BLOCK, &host, t, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  t->init(st, &su, NULL);
  DAW_BRIDGE *br = daw_bridge_of(st);
  char err[256];
  int w = 0, h = 0, r = 1;
  uint32_t win = 0;
  double t0 = secs();
  if (!br) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name, vh.error);
  } else if (!daw_vst3_bridge_editor(br, 1, c->name, &w, &h, &win, err,
                                     sizeof err)) {
    fprintf(stderr, "ctui-daw: %s: no editor: %s\n", c->name, err);
  } else {
    printf("%s: its editor shown in %.0f ms, %d x %d (X window 0x%x)\n",
           c->name, (secs() - t0) * 1e3, w, h, win);
    fflush(stdout);
    r = 0;
    while (secs() - t0 < secs_max && daw_vst3_bridge_editor_shown(br)) {
      DAW_VST3_EVENT ev[16];
      int n = daw_vst3_bridge_events(br, ev, 16);
      for (int k = 0; k < n; k++) {
        printf("  told: %u (id %u, %g)\n", ev[k].kind, ev[k].id, ev[k].value);
      }
      if (br->dead || daw_vst3_bridge_pid(br) <= 0) {
        break;
      }
      nanosleep(&(struct timespec){0, 50000000}, NULL);
    }
    printf("  %s after %.1f s\n",
           daw_vst3_bridge_editor_shown(br) ? "closed" : "closed by its window",
           secs() - t0);
  }
  t->fini(st);
  free(st);
  daw_vst3_type_free(t);
  return r;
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
  char helper[4096], cache[4096];
  if (!daw_vst3_helper_path(helper, sizeof helper)) {
    fprintf(stderr, "ctui-daw: no ctui-daw-vst3 beside ctui-daw "
                    "($CTUI_DAW_VST3 names another)\n");
    return 1;
  }
  DAW_VST3_SCAN_OPTS o = {.helper = helper};
  if (daw_vst3_cache_path(cache, sizeof cache)) {
    o.cache = cache;
    if (rescan) {
      unlink(cache);
    }
  }
  char **dirs = daw_vst3_search_paths();
  char **bundles = daw_vst3_find((const char *const *)dirs);
  DAW_VST3_PLUGINS p;
  uint32_t scanned = 0;
  int ok =
      daw_vst3_scan_bundles(&p, (const char *const *)bundles, &o, &scanned);
  if (try) {
    int r = 1, found = 0;
    for (uint32_t i = 0; ok && i < p.n && !found; i++) {
      for (uint32_t k = 0; k < p.bundles[i].n_classes && !found; k++) {
        const DAW_VST3_CLASS *c = &p.bundles[i].classes[k];
        if (strcmp(c->cid, try) == 0 || strcasecmp(c->name, try) == 0) {
          found = 1;
          r = edit ? editor_plugin(&p.bundles[i], c, helper, edit_secs)
                   : try_plugin(&p.bundles[i], c, helper);
        }
      }
    }
    if (!found) {
      fprintf(stderr, "ctui-daw: no plugin %s\n", try);
    }
    daw_vst3_plugins_free(&p);
    daw_vst3_list_free(bundles);
    daw_vst3_list_free(dirs);
    return r;
  }
  for (uint32_t i = 0; ok && i < p.n; i++) {
    const DAW_VST3_BUNDLE *b = &p.bundles[i];
    printf("%s%s%s\n", b->path, b->error ? ": " : "", b->error ? b->error : "");
    for (uint32_t k = 0; k < b->n_classes; k++) {
      const DAW_VST3_CLASS *c = &b->classes[k];
      if (c->error) {
        printf("  %s: %s\n", c->name, c->error);
        continue;
      }
      /* a class without a vendor of its own has the factory's (Serum 2) */
      printf("  %s (%s, %s) -- %s, %u parameters, %u in / %u out", c->name,
             c->instrument               ? "instrument"
             : daw_vst3_class_note_fx(c) ? "MIDI effect"
                                         : "effect",
             c->vendor && *c->vendor ? c->vendor
             : b->vendor             ? b->vendor
                                     : "",
             c->sub, c->n_params, c->n_inputs, c->n_outputs);
      /* its IMidiMapping (channel 1's): the controllers it takes */
      uint32_t ccs = 0;
      int wheel = 0, bend = 0, pressure = 0;
      for (uint32_t m = 0; m < c->n_midi; m++) {
        if (c->midi[m].channel == 0) {
          ccs += c->midi[m].controller < 128;
          wheel |= c->midi[m].controller == 1;
          bend |= c->midi[m].controller == DAW_CTL_BEND;
          pressure |= c->midi[m].controller == DAW_CTL_PRESSURE;
        }
      }
      if (c->n_midi) {
        printf("; MIDI: %u CCs%s%s%s", ccs, wheel ? ", the wheel" : "",
               bend ? ", bend" : "", pressure ? ", pressure" : "");
      }
      printf("\n");
    }
  }
  fprintf(stderr, "%u bundles, %u scanned now%s%s\n", ok ? p.n : 0, scanned,
          o.cache ? ", the rest from " : "", o.cache ? o.cache : "");
  daw_vst3_plugins_free(&p);
  daw_vst3_list_free(bundles);
  daw_vst3_list_free(dirs);
  return ok ? 0 : 1;
}
