/* d6c1: the plugins a run knows (io/plugins.c) -- the cache's at once,
 * the rest scanned behind, a second start from the cache alone -- and a
 * plugin added fresh taking its own values and state from the instance
 * the plan made, not the scan's defaults. d6c3: their states kept,
 * saved with projects and presets and set back, a plugin not installed
 * kept as a placeholder, a crashed one started again. */

#define _GNU_SOURCE

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/edit.h"
#include "engine/plan.h"
#include "engine/render.h"
#include "import/files.h"
#include "import/preset.h"
#include "import/project.h"
#include "io/plugins.h"
#include "io/vst3dev.h"
#include "io/vst3host.h"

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

/* a project of one track playing GAIN, adopted from a live-like plan
 * (offline: every block waited for) */
static DAW_PROJECT *gain_project(DAW_HOST *host, DAW_PLAN **pl,
                                 DAW_DEVICE **d) {
  DAW_PROJECT *p = daw_project_new(48000);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "g", DAW_TRACK_AUDIO, -1);
  *d = daw_chain_add(&t->chain, GAIN);
  (*d)->data = daw_bridge_data_add(p, NULL, 0);
  char err[256];
  *pl = daw_plan_build_host(p, NULL, host, err, sizeof err);
  daw_plugins_adopt(p, *pl);
  return p;
}

/* the .vst3state files in dir/plugins */
static int state_files(const char *pdir, char *last, size_t cap) {
  char path[700];
  snprintf(path, sizeof path, "%s/plugins", pdir);
  DIR *dp = opendir(path);
  struct dirent *e;
  int n = 0;
  while (dp && (e = readdir(dp))) {
    if (strstr(e->d_name, ".vst3state")) {
      n++;
      snprintf(last, cap, "%s", e->d_name);
    }
  }
  if (dp) {
    closedir(dp);
  }
  return n;
}

static void test_project(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *pl;
  DAW_DEVICE *d;
  DAW_PROJECT *p = gain_project(&host, &pl, &d);
  DAW_BRIDGE_DATA *bd = (DAW_BRIDGE_DATA *)d->data;
  DAW_TEST_ASSERT(pl && bd->state && !bd->fresh, "a gain, adopted");
  daw_device_show(d, 0, 1);
  DAW_TEST_ASSERT(daw_plugins_keep(p, pl, 0) == 0 &&
                      daw_plugins_keep(p, pl, 1) == 1,
                  "kept: none it plays on, all of them for a save");

  char pdir[600], err[512], warn[512], name[300];
  snprintf(pdir, sizeof pdir, "%s/proj", dir);
  DAW_TEST_ASSERT(daw_project_save(p, pdir, err, sizeof err), "saved (%s)",
                  err);
  DAW_TEST_ASSERT(state_files(pdir, name, sizeof name) == 1,
                  "its state a file of its own: plugins/%s", name);
  char file[700];
  snprintf(file, sizeof file, "%s/project.json", pdir);
  char *text = daw_file_text(file, 1u << 20, "a project", err, sizeof err);
  DAW_TEST_ASSERT(text && strstr(text, "\"plugin\": {\"format\": \"vst3\"") &&
                      strstr(text, "\"state\": \"plugins/") &&
                      strstr(text, "\"shown\": ["),
                  "the file names the plugin, its state and its knobs");
  free(text);

  DAW_PROJECT *q =
      daw_project_load(pdir, 0, err, sizeof err, warn, sizeof warn);
  DAW_DEVICE *e = q && q->n_tracks && q->tracks[0]->chain.n_devices
                      ? q->tracks[0]->chain.devices[0]
                      : NULL;
  const DAW_BRIDGE_DATA *qd = e ? e->data : NULL;
  DAW_TEST_ASSERT(e && e->type == d->type && qd && !qd->fresh &&
                      qd->state_len == bd->state_len &&
                      !memcmp(qd->state, bd->state, bd->state_len),
                  "loaded: the same plugin, its state as saved (%s)", err);
  DAW_TEST_ASSERT(e && e->configured && e->n_shown == 1 && e->shown[0] == 0,
                  "its knobs as picked");
  DAW_PLAN *ql =
      q ? daw_plan_build_host(q, NULL, &host, err, sizeof err) : NULL;
  void *st = ql && e ? (void *)daw_plan_state(ql, e->id) : NULL;
  DAW_BRIDGE *b = st ? daw_bridge_of(st) : NULL;
  void *blob = NULL;
  size_t len = 0;
  DAW_TEST_ASSERT(b && daw_vst3_bridge_get_state(b, &blob, &len) &&
                      len == bd->state_len && !memcmp(blob, bd->state, len),
                  "its instance started from it");
  free(blob);
  daw_plan_free(ql);

  /* a state since replaced: the file the project no longer names goes */
  ((unsigned char *)bd->state)[0] ^= 0xff;
  char again[300];
  DAW_TEST_ASSERT(daw_project_save(p, pdir, err, sizeof err) &&
                      state_files(pdir, again, sizeof again) == 1 &&
                      strcmp(again, name),
                  "saved again: one state file, the new one");
  ((unsigned char *)bd->state)[0] ^= 0xff;

  /* removed: its state kept with it before the instance goes, so an
   * undo brings it back as it was */
  DAW_HISTORY *h = daw_history_new(p, 16);
  free(bd->state);
  bd->state = NULL;
  bd->state_len = 0;
  daw_edit_begin(h, "Remove", 0);
  daw_edit_remove(h, &p->tracks[0]->chain, 0);
  daw_edit_end(h);
  DAW_TEST_ASSERT(daw_plugins_keep(p, pl, 0) == 1 && bd->state && bd->state_len,
                  "a removed plugin's state kept with its device");
  daw_history_free(h);
  daw_plan_free(pl);
  daw_project_free(q);
  daw_project_free(p);
}

static void test_placeholder(void) {
  char pdir[600], err[512], warn[512], file[700];
  snprintf(pdir, sizeof pdir, "%s/elsewhere", dir);
  snprintf(file, sizeof file, "%s/plugins", pdir);
  daw_file_mkdirs(file);
  snprintf(file, sizeof file, "%s/plugins/0123456789abcdef.vst3state", pdir);
  daw_file_write(file, "\0\1\2\3", 4, err, sizeof err);
  snprintf(file, sizeof file, "%s/project.json", pdir);
  daw_file_put(
      file,
      "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
      " \"length\": 960, \"tracks\": [{\"id\": 1, \"name\": \"S\","
      " \"kind\": \"midi\", \"chain\": {\"devices\": [{\"type\":"
      " \"vst3.00000000000000000000000000000BAD\", \"id\": 1, \"plugin\":"
      " {\"format\": \"vst3\", \"name\": \"Nowhere\", \"vendor\": \"V\","
      " \"id\": \"00000000000000000000000000000BAD\", \"instrument\": true},"
      " \"state\": \"plugins/0123456789abcdef.vst3state\","
      " \"params\": {\"1\": 0.5}}]}}]}\n",
      err, sizeof err);
  DAW_PROJECT *p =
      daw_project_load(pdir, 0, err, sizeof err, warn, sizeof warn);
  DAW_DEVICE *d = p && p->n_tracks && p->tracks[0]->chain.n_devices
                      ? p->tracks[0]->chain.devices[0]
                      : NULL;
  const DAW_PLUGIN *pg = d && daw_device_missing(d) ? d->data : NULL;
  DAW_TEST_ASSERT(pg && !strcmp(d->type->id, "daw.missing_instrument") &&
                      !strcmp(pg->name, "Nowhere") && pg->state &&
                      strstr(pg->state, "0123456789abcdef.vst3state") &&
                      strstr(warn, "Nowhere (vst3) isn't installed here"),
                  "a plugin not here: a placeholder keeping its state (%s%s)",
                  err, warn);
  char name[300];
  DAW_TEST_ASSERT(p && daw_project_save(p, pdir, err, sizeof err) &&
                      state_files(pdir, name, sizeof name) == 1,
                  "saved back: its state file kept (%s)", err);
  daw_project_free(p);
}

static void test_preset(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *pl;
  DAW_DEVICE *d;
  DAW_PROJECT *p = gain_project(&host, &pl, &d);
  const DAW_BRIDGE_DATA *bd = d->data;
  char *text = daw_preset_text(d);
  DAW_TEST_ASSERT(text && strstr(text, "\"state64\": \""),
                  "a preset holds the state inline");
  char err[256];
  DAW_CHAIN *c = &p->tracks[0]->chain;
  DAW_DEVICE *e =
      text ? daw_preset_build(p, c, 1, text, 0, err, sizeof err) : NULL;
  const DAW_BRIDGE_DATA *ed = e ? e->data : NULL;
  DAW_TEST_ASSERT(ed && !ed->fresh && ed->state_len == bd->state_len &&
                      !memcmp(ed->state, bd->state, bd->state_len),
                  "built back: the same state (%s)", err);
  free(text);
  const char *other =
      "{\"ctui-daw\": \"preset\", \"version\": 1, \"device\": {\"type\":"
      " \"vst3.00000000000000000000000000000BAD\", \"plugin\": {\"format\":"
      " \"vst3\", \"name\": \"Nowhere\", \"id\": \"x\"}, \"params\": {}}}";
  DAW_TEST_ASSERT(!daw_preset_build(p, c, 0, other, 0, err, sizeof err) &&
                      strstr(err, "Nowhere (vst3): not installed here"),
                  "a preset of a plugin not here: refused (%s)", err);
  daw_plan_free(pl);
  daw_project_free(p);
}

static void test_restart(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *pl;
  DAW_DEVICE *d;
  DAW_PROJECT *p = gain_project(&host, &pl, &d);
  uint32_t lat = 1;
  DAW_TEST_ASSERT(daw_plugins_status(d, pl, &lat) == DAW_PLUGIN_RUNNING &&
                      lat == 0,
                  "running, no latency");
  void *st = (void *)daw_plan_state(pl, d->id);
  int pid = daw_vst3_bridge_pid(daw_bridge_of(st));
  kill(pid, SIGKILL);
  for (int i = 0;
       i < 200 && daw_plugins_status(d, pl, NULL) != DAW_PLUGIN_CRASHED; i++) {
    nanosleep(&(struct timespec){0, 5000000}, NULL);
  }
  DAW_TEST_ASSERT(daw_plugins_status(d, pl, NULL) == DAW_PLUGIN_CRASHED,
                  "its helper killed: crashed");
  const DAW_BRIDGE_DATA *old = d->data;
  DAW_TEST_ASSERT(daw_plugins_keep(p, pl, 1) == 0,
                  "a crashed one's state isn't asked for");
  DAW_TEST_ASSERT(daw_plugins_restart(p, d) && d->data != old &&
                      ((const DAW_BRIDGE_DATA *)d->data)->state_len ==
                          old->state_len,
                  "restarted: new data, the state it last gave");
  char err[256];
  DAW_PLAN *next = daw_plan_build_host(p, pl, &host, err, sizeof err);
  DAW_TEST_ASSERT(next &&
                      daw_plugins_status(d, next, NULL) == DAW_PLUGIN_RUNNING &&
                      daw_plan_kept(next) == 0,
                  "the next plan plays it in a new instance");
  daw_plan_free(next);
  daw_plan_free(pl);
  daw_project_free(p);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  env();
  test_start();
  test_adopt();
  test_project();
  test_placeholder();
  test_preset();
  test_restart();
  daw_plugins_fini();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
