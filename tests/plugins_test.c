/* d6c1: the plugins a run knows (io/plugins.c) -- the cache's at once,
 * the rest scanned behind, a second start from the cache alone -- and a
 * plugin added fresh taking its own values and state from the instance
 * the plan made, not the scan's defaults. */

#define _GNU_SOURCE

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/plan.h"
#include "engine/render.h"
#include "io/plugins.h"
#include "io/vst3dev.h"

#define TEST_BUNDLE VST3_TEST "/ctui-daw-test.vst3"
#define GAIN "vst3.C7D1A0E16A2B4C3D9E8F706152433A01"
#define SINE "vst3.C7D1A0E16A2B4C3D9E8F706152433A03"

static char dir[] = "/tmp/ctui-daw-plugins-XXXXXX";

/* a folder of plugins holding the test bundle only (its crashing and
 * hanging builds are vst3_test's), the cache and the helper set */
static void env(void) {
  char path[600], to[4096];
  snprintf(path, sizeof path, "%s/vst3", dir);
  mkdir(path, 0755);
  snprintf(path, sizeof path, "%s/vst3/ctui-daw-test.vst3", dir);
  if (!realpath(TEST_BUNDLE, to) || symlink(to, path) != 0) {
    printf("  no bundle to link\n");
  }
  snprintf(path, sizeof path, "%s/vst3", dir);
  setenv("VST3_PATH", path, 1);
  snprintf(path, sizeof path, "%s/cache", dir);
  setenv("XDG_CACHE_HOME", path, 1);
  setenv("CTUI_DAW_VST3", VST3_HELPER, 1);
}

static void test_start(void) {
  DAW_TEST_ASSERT(!daw_plugins_init() && !daw_device_type(GAIN),
                  "a first start: nothing cached, nothing known");
  DAW_TEST_ASSERT(daw_plugins_rescan() && daw_plugins_scanning(),
                  "the scan behind started");
  daw_plugins_wait();
  DAW_TEST_ASSERT(!daw_plugins_scanning() && daw_device_type(GAIN) &&
                      daw_device_type(SINE) && daw_plugins_list()->n == 1,
                  "it finished: both classes are types");
  daw_plugins_fini();
  DAW_TEST_ASSERT(!daw_device_type(GAIN), "gone with the run");

  /* a second start: the cache's at once, no helper run (none there) */
  setenv("CTUI_DAW_VST3", "/bin/false", 1);
  DAW_TEST_ASSERT(daw_plugins_init() && daw_device_type(GAIN) &&
                      daw_device_type(SINE),
                  "the next start: known from the cache at once");
  daw_plugins_fini();
  setenv("CTUI_DAW_VST3", VST3_HELPER, 1);
  daw_plugins_init();
}

static void test_adopt(void) {
  if (!daw_device_type(SINE)) {
    return;
  }
  DAW_PROJECT *p = daw_project_new(48000);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "s", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, SINE);
  DAW_BRIDGE_DATA *bd = daw_bridge_data_add(p, NULL, 0);
  d->data = bd;
  /* what the scan said is the default, made wrong on purpose: the
   * plugin's own (0.5) must win */
  d->params[0] = 0.125f;
  DAW_CLIP *c = daw_clip_add(t, 0, p->length);
  daw_clip_note(c, 0, DAW_PPQN, 69, 1.0f);
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  char err[256];
  DAW_PLAN *pl = daw_plan_build_host(p, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(pl && bd->fresh, "a plan with a fresh plugin");
  DAW_TEST_ASSERT(daw_plugins_adopt(p, pl) == 1 && !bd->fresh &&
                      d->params[0] == 0.5f && bd->state && bd->state_len,
                  "adopted: its own value (%g), its state (%zu bytes)",
                  d->params[0], bd->state_len);
  DAW_TEST_ASSERT(daw_plugins_adopt(p, pl) == 0, "only once");
  daw_plan_free(pl);

  /* rendered, fresh: it plays as it loaded (level 0.5), the model's
   * 0.125 never sent */
  bd->fresh = 1;
  d->params[0] = 0.125f;
  DAW_RENDER r;
  static float out[4096 * 2];
  float peak = 0;
  if (daw_render_open_host(&r, p, 0, &host, err, sizeof err)) {
    daw_render_next(&r, out, 4096);
    daw_render_close(&r);
  }
  for (size_t i = 0; i < 4096 * 2; i++) {
    peak = fabsf(out[i]) > peak ? fabsf(out[i]) : peak;
  }
  /* the track's mixer at unity, a pan law at the centre: below 0.5,
   * well above 0.125 */
  DAW_TEST_ASSERT(peak > 0.3f && peak <= 0.5f,
                  "a fresh plugin plays its own patch, not the model's "
                  "(peak %.3f)",
                  peak);
  daw_project_free(p);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  env();
  test_start();
  test_adopt();
  daw_plugins_fini();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
