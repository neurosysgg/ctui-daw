/* d6c1: the plugins a run knows (io/plugins/plugins.c) -- the cache's at once,
 * the rest scanned behind, a second start from the cache alone -- and a
 * plugin added fresh taking its own values and state from the instance
 * the plan made, not the scan's defaults. d6c3: their states kept,
 * saved with projects and presets and set back, a plugin not installed
 * kept as a placeholder, a crashed one started again. d6c4: .vstpreset
 * files, and placeholders whose plugin is installed played. */

#define _GNU_SOURCE

#include "test_proc.h"

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/control.h"
#include "engine/edit.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/dawproject/dawproject.h"
#include "import/files.h"
#include "import/preset.h"
#include "import/project.h"
#include "io/plugins/plugins.h"
#include "io/plugins/vst3dev.h"
#include "io/plugins/vst3host.h"
#include "io/plugins/vstpreset.h"
#include "os/os.h"
#include "zip_write.h"

#define TEST_BUNDLE VST3_TEST "/ctui-daw-test.vst3"
#define GAIN "vst3.C7D1A0E16A2B4C3D9E8F706152433A01"
#define SINE "vst3.C7D1A0E16A2B4C3D9E8F706152433A03"

static char dir[] = "/tmp/ctui-daw-plugins-XXXXXX";

/* a folder of plugins holding the test bundle only (its crashing and
 * hanging builds are vst3_test's), the cache and the helper set */
static void env(void) {
  char path[600];
  snprintf(path, sizeof path, "%s/vst3", dir);
  daw_os_mkdir(path, 0755);
#ifdef _WIN32 /* no links to count on: its module copied */
  snprintf(path, sizeof path, "%s/vst3/ctui-daw-test.vst3", dir);

  if (!CopyFileA(TEST_BUNDLE "/Contents/x86_64-win/ctui-daw-test.vst3", path,
                 FALSE)) {
    printf("  no bundle to copy\n");
  }
#else
  char to[4096];
  snprintf(path, sizeof path, "%s/vst3/ctui-daw-test.vst3", dir);

  if (!realpath(TEST_BUNDLE, to) || symlink(to, path) != 0) {
    printf("  no bundle to link\n");
  }
#endif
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

  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "s", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *device = daw_chain_add(&track->chain, SINE);
  DAW_BRIDGE_DATA *data = daw_bridge_data_add(project, NULL, 0);

  device->data = data;
  /* what the scan said is the default, made wrong on purpose: the
   * plugin's own (0.5) must win */
  device->params[0] = 0.125f;
  DAW_CLIP *clip = daw_clip_add(track, 0, project->length);
  daw_clip_note(clip, 0, DAW_PPQN, 69, 1.0f);
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  char err[256];
  DAW_PLAN *plan = daw_plan_build_host(project, NULL, &host, err, sizeof err);

  DAW_TEST_ASSERT(plan && data->fresh, "a plan with a fresh plugin");
  DAW_TEST_ASSERT(daw_plugins_adopt(project, plan) == 1 && !data->fresh &&
                      device->params[0] == 0.5f && data->state &&
                      data->state_len,
                  "adopted: its own value (%g), its state (%zu bytes)",
                  device->params[0], data->state_len);
  DAW_TEST_ASSERT(daw_plugins_adopt(project, plan) == 0, "only once");
  daw_plan_free(plan);

  /* rendered, fresh: it plays as it loaded (level 0.5), the model's
   * 0.125 never sent */
  data->fresh = 1;
  device->params[0] = 0.125f;
  DAW_RENDER render;
  static float out[4096 * 2];
  float peak = 0;

  if (daw_render_open_host(&render, project, 0, &host, err, sizeof err)) {
    daw_render_next(&render, out, 4096);
    daw_render_close(&render);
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
  daw_project_free(project);
}

/* a project of one track playing GAIN, adopted from a live-like plan
 * (offline: every block waited for) */
static DAW_PROJECT *gain_project(DAW_HOST *host, DAW_PLAN **plan,
                                 DAW_DEVICE **devices) {
  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "g", DAW_TRACK_AUDIO, -1);

  *devices = daw_chain_add(&track->chain, GAIN);
  (*devices)->data = daw_bridge_data_add(project, NULL, 0);
  char err[256];

  *plan = daw_plan_build_host(project, NULL, host, err, sizeof err);
  daw_plugins_adopt(project, *plan);
  return project;
}

/* the .vst3state files in dir/plugins */
static int state_files(const char *pdir, char *last, size_t cap) {
  char path[700];
  snprintf(path, sizeof path, "%s/plugins", pdir);
  DAW_OS_DIR *dp = daw_os_opendir(path);
  const DAW_OS_DIRENT *entry;
  int count = 0;

  while (dp && (entry = daw_os_readdir(dp))) {
    if (strstr(entry->d_name, ".vst3state")) {
      count++;
      snprintf(last, cap, "%s", entry->d_name);
    }
  }

  if (dp) {
    daw_os_closedir(dp);
  }

  return count;
}

static void test_project(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *plan;
  DAW_DEVICE *device;
  DAW_PROJECT *project = gain_project(&host, &plan, &device);
  DAW_BRIDGE_DATA *data = (DAW_BRIDGE_DATA *)device->data;

  DAW_TEST_ASSERT(plan && data->state && !data->fresh, "a gain, adopted");
  daw_device_show(device, 0, 1);
  DAW_TEST_ASSERT(daw_plugins_keep(project, plan, 0) == 0 &&
                      daw_plugins_keep(project, plan, 1) == 1,
                  "kept: none it plays on, all of them for a save");

  char pdir[600];
  char err[512];
  char warn[512];
  char name[300];

  snprintf(pdir, sizeof pdir, "%s/proj", dir);
  DAW_TEST_ASSERT(daw_project_save(project, pdir, err, sizeof err),
                  "saved (%s)", err);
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

  DAW_PROJECT *reloaded =
      daw_project_load(pdir, 0, err, sizeof err, warn, sizeof warn);
  DAW_DEVICE *track =
      reloaded && reloaded->n_tracks && reloaded->tracks[0]->chain.n_devices
          ? reloaded->tracks[0]->chain.devices[0]
          : NULL;
  const DAW_BRIDGE_DATA *qd = track ? track->data : NULL;

  DAW_TEST_ASSERT(track && track->type == device->type && qd && !qd->fresh &&
                      qd->state_len == data->state_len &&
                      !memcmp(qd->state, data->state, data->state_len),
                  "loaded: the same plugin, its state as saved (%s)", err);
  DAW_TEST_ASSERT(track && track->configured && track->n_shown == 1 &&
                      track->shown[0] == 0,
                  "its knobs as picked");
  DAW_PLAN *ql =
      reloaded ? daw_plan_build_host(reloaded, NULL, &host, err, sizeof err)
               : NULL;
  void *state = ql && track ? (void *)daw_plan_state(ql, track->id) : NULL;
  DAW_BRIDGE *bridge = state ? daw_bridge_of(state) : NULL;
  void *blob = NULL;
  size_t len = 0;

  DAW_TEST_ASSERT(bridge && daw_vst3_bridge_get_state(bridge, &blob, &len) &&
                      len == data->state_len && !memcmp(blob, data->state, len),
                  "its instance started from it");
  free(blob);
  daw_plan_free(ql);

  /* a state since replaced: the old file stays for project.json.bak, one
   * save more and nothing names it */
  ((unsigned char *)data->state)[0] ^= 0xff;
  char again[300];

  DAW_TEST_ASSERT(daw_project_save(project, pdir, err, sizeof err) &&
                      state_files(pdir, again, sizeof again) == 2,
                  "saved again: the new state file, the .bak's still there");
  DAW_TEST_ASSERT(daw_project_save(project, pdir, err, sizeof err) &&
                      state_files(pdir, again, sizeof again) == 1 &&
                      strcmp(again, name),
                  "and again: one state file, the new one");
  ((unsigned char *)data->state)[0] ^= 0xff;

  /* removed: its state kept with it before the instance goes, so an
   * undo brings it back as it was */
  DAW_HISTORY *history = daw_history_new(project, 16);
  free(data->state);
  data->state = NULL;
  data->state_len = 0;
  daw_edit_begin(history, "Remove", 0);
  daw_edit_remove(history, &project->tracks[0]->chain, 0);
  daw_edit_end(history);
  DAW_TEST_ASSERT(daw_plugins_keep(project, plan, 0) == 1 && data->state &&
                      data->state_len,
                  "a removed plugin's state kept with its device");
  daw_history_free(history);
  daw_plan_free(plan);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_placeholder(void) {
  char pdir[600];
  char err[512];
  char warn[512];
  char file[700];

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
  DAW_PROJECT *project =
      daw_project_load(pdir, 0, err, sizeof err, warn, sizeof warn);
  DAW_DEVICE *device =
      project && project->n_tracks && project->tracks[0]->chain.n_devices
          ? project->tracks[0]->chain.devices[0]
          : NULL;
  const DAW_PLUGIN *plugin =
      device && daw_device_missing(device) ? device->data : NULL;
  DAW_TEST_ASSERT(
      plugin && !strcmp(device->type->id, "daw.missing_instrument") &&
          !strcmp(plugin->name, "Nowhere") && plugin->state &&
          strstr(plugin->state, "0123456789abcdef.vst3state") &&
          strstr(warn, "Nowhere (vst3) isn't installed here"),
      "a plugin not here: a placeholder keeping its state (%s%s)", err, warn);
  char name[300];

  DAW_TEST_ASSERT(project && daw_project_save(project, pdir, err, sizeof err) &&
                      state_files(pdir, name, sizeof name) == 1,
                  "saved back: its state file kept (%s)", err);
  daw_project_free(project);
}

static void test_preset(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *plan;
  DAW_DEVICE *device;
  DAW_PROJECT *project = gain_project(&host, &plan, &device);
  const DAW_BRIDGE_DATA *data = device->data;
  char *text = daw_preset_text(device);
  DAW_TEST_ASSERT(text && strstr(text, "\"state64\": \""),
                  "a preset holds the state inline");
  char err[256];
  DAW_CHAIN *chain = &project->tracks[0]->chain;
  DAW_DEVICE *dev =
      text ? daw_preset_build(project, chain, 1, text, 0, err, sizeof err)
           : NULL;
  const DAW_BRIDGE_DATA *ed = dev ? dev->data : NULL;

  DAW_TEST_ASSERT(ed && !ed->fresh && ed->state_len == data->state_len &&
                      !memcmp(ed->state, data->state, data->state_len),
                  "built back: the same state (%s)", err);
  free(text);
  const char *other =
      "{\"ctui-daw\": \"preset\", \"version\": 1, \"device\": {\"type\":"
      " \"vst3.00000000000000000000000000000BAD\", \"plugin\": {\"format\":"
      " \"vst3\", \"name\": \"Nowhere\", \"id\": \"x\"}, \"params\": {}}}";

  DAW_TEST_ASSERT(
      !daw_preset_build(project, chain, 0, other, 0, err, sizeof err) &&
          strstr(err, "Nowhere (vst3): not installed here"),
      "a preset of a plugin not here: refused (%s)", err);
  daw_plan_free(plan);
  daw_project_free(project);
}

static void test_restart(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *plan;
  DAW_DEVICE *device;
  DAW_PROJECT *project = gain_project(&host, &plan, &device);
  uint32_t lat = 1;
  DAW_TEST_ASSERT(
      daw_plugins_status(device, plan, &lat) == DAW_PLUGIN_RUNNING && lat == 0,
      "running, no latency");
  void *state = (void *)daw_plan_state(plan, device->id);
  int pid = daw_vst3_bridge_pid(daw_bridge_of(state));

  daw_test_kill(pid);
  for (int i = 0;
       i < 200 && daw_plugins_status(device, plan, NULL) != DAW_PLUGIN_CRASHED;
       i++) {
    nanosleep(&(struct timespec){0, 5000000}, NULL);
  }

  DAW_TEST_ASSERT(daw_plugins_status(device, plan, NULL) == DAW_PLUGIN_CRASHED,
                  "its helper killed: crashed");
  const DAW_BRIDGE_DATA *old = device->data;

  DAW_TEST_ASSERT(daw_plugins_keep(project, plan, 1) == 0,
                  "a crashed one's state isn't asked for");
  DAW_TEST_ASSERT(daw_plugins_restart(project, device) && device->data != old &&
                      ((const DAW_BRIDGE_DATA *)device->data)->state_len ==
                          old->state_len,
                  "restarted: new data, the state it last gave");
  char err[256];
  DAW_PLAN *next = daw_plan_build_host(project, plan, &host, err, sizeof err);

  DAW_TEST_ASSERT(
      next && daw_plugins_status(device, next, NULL) == DAW_PLUGIN_RUNNING &&
          daw_plan_kept(next) == 0,
      "the next plan plays it in a new instance");
  daw_plan_free(next);
  daw_plan_free(plan);
  daw_project_free(project);
}

/* the gain's state: its gain and bypass (doubles), no controller's */
static void *gain_state(double gain, size_t *len) {
  static unsigned char bytes[24];
  uint32_t cluster = 16;
  uint32_t tl = 0;
  double values[2] = {gain, 0};

  memcpy(bytes, &cluster, 4);
  memcpy(bytes + 4, values, 16);
  memcpy(bytes + 20, &tl, 4);
  *len = sizeof bytes;

  return bytes;
}

static void test_vstpreset(void) {
  size_t blen;
  size_t plen;
  size_t rlen;
  const void *blob = gain_state(0.25, &blen);
  void *preset =
      daw_vstpreset_make("C7D1A0E16A2B4C3D9E8F706152433A01", blob, blen, &plen);
  char cid[33];
  void *back = NULL;

  DAW_TEST_ASSERT(preset && plen > 48 && !memcmp(preset, "VST3", 4) &&
                      daw_vstpreset_read(preset, plen, cid, &back, &rlen) &&
                      rlen == blen && !memcmp(back, blob, blen) &&
                      !strcmp(cid, "C7D1A0E16A2B4C3D9E8F706152433A01"),
                  "a preset made and read back: the same state, its class");
  free(back);
  /* broken ones: refused, never read past their end */
  int refused = 1;

  for (size_t count = 0; preset && count < plen; count++) {
    void *b = malloc(count ? count : 1);
    memcpy(b, preset, count);
    void *out = NULL;
    size_t ol;

    if (daw_vstpreset_read(b, count, NULL, &out, &ol)) {
      refused = 0;
      free(out);
    }

    free(b);
  }

  DAW_TEST_ASSERT(refused, "every cut-short preset refused");
  unsigned char *bad = preset;

  bad[plen - 20 - 4 + 4 - 4] ^= 0; /* the list untouched; its count huge: */
  memcpy(bad + (plen - 8 - 20), "\xff\xff\xff\x7f", 4);
  void *out = NULL;
  size_t ol;
  DAW_TEST_ASSERT(!daw_vstpreset_read(bad, plen, NULL, &out, &ol),
                  "a list claiming more entries than it holds refused");
  free(preset);
}

static void test_resolve(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  char path[600];
  char err[256];
  char report[512] = "";
  size_t blen;
  size_t plen;
  const void *blob = gain_state(0.25, &blen);
  void *preset =
      daw_vstpreset_make("C7D1A0E16A2B4C3D9E8F706152433A01", blob, blen, &plen);

  snprintf(path, sizeof path, "%s/gain.vstpreset", dir);
  daw_file_write(path, preset, plen, err, sizeof err);
  free(preset);

  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "g", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *side = daw_track_add(project, "s", DAW_TRACK_AUDIO, -1);
  /* a .dawproject's: its id written its own way, its state a preset */
  DAW_PLUGIN *plugin = daw_plugin_add(project, "vst3", "Test Gain", "ctui-daw",
                                      "{c7d1a0e1-6a2b4c3d-9e8f7061-52433a01}");
  plugin->state = strdup(path);
  DAW_DEVICE *missing = daw_chain_add(&track->chain, "daw.missing");

  missing->data = plugin;
  missing->bypass = 1;
  missing->input[1] = (DAW_ROUTE){side->id, DAW_TAP_POST_FX};
  /* a lane on it by the parameter's index (an .flp's, fl3) */
  DAW_ENVELOPE *lane = daw_env_get(track, DAW_AUTO_DEVICE, missing->id, 0);
  daw_env_insert(lane, 0, 0.5f);
  /* one not installed, one in a rack, one whose state won't read */
  DAW_PLUGIN *gone = daw_plugin_add(project, "vst3", "Nowhere", "",
                                    "00000000000000000000000000000BAD");
  daw_chain_add(&track->chain, "daw.missing")->data = gone;
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *chain = rack ? daw_rack_add_chain(rack, "c") : NULL;
  DAW_PLUGIN *in = daw_plugin_add(project, "vst3", "Test Gain", "",
                                  "C7D1A0E16A2B4C3D9E8F706152433A01");

  in->state = strdup("/nonexistent.vstpreset");
  if (chain) {
    daw_chain_add(chain, "daw.missing")->data = in;
  }

  DAW_TEST_ASSERT(daw_plugins_resolve(project, report, sizeof report) == 2,
                  "two placeholders installed now played");
  DAW_DEVICE *device = track->chain.devices[0];

  DAW_TEST_ASSERT(!strcmp(device->type->id, GAIN) && device->bypass &&
                      device->input[1].track == side->id &&
                      daw_device_missing(track->chain.devices[1]) && chain &&
                      !strcmp(chain->devices[0]->type->id, GAIN),
                  "in place, its bypass and sidechain kept; the one not "
                  "here still a placeholder; the rack's too");
  DAW_TEST_ASSERT(lane->device == device->id && lane->param == 0 &&
                      daw_env_info(project, track, lane, NULL),
                  "its lane moved onto the plugin, its parameter by the "
                  "index");
  DAW_TEST_ASSERT(strstr(report, "Test Gain: its state won't read"),
                  "a state that won't read reported (%s)", report);
  const DAW_BRIDGE_DATA *data = device->data;
  DAW_TEST_ASSERT(data && data->fresh && data->state_len == blen,
                  "fresh, with the preset's state");
  int gi = -1;

  for (uint32_t i = 0; i < device->type->n_params; i++) {
    gi = gi < 0 && !strcmp(device->type->params[i].name, "Gain") ? (int)i : gi;
  }

  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  device->bypass = 0; /* a bypassed device has no instance to read */
  DAW_PLAN *plan = daw_plan_build_host(project, NULL, &host, err, sizeof err);

  daw_plugins_adopt(project, plan);
  DAW_TEST_ASSERT(gi >= 0 && fabsf(device->params[gi] - 0.25f) < 1e-6f,
                  "its gain the preset's, read back (%g)",
                  gi >= 0 ? device->params[gi] : -1.0);
  daw_plan_free(plan);

  /* saved before it ever played: fresh in the file, so the next load
   * reads its values back again instead of sending the scan's */
  DAW_PROJECT *other = daw_project_new(48000);
  DAW_TRACK *track_g = daw_track_add(other, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *reloaded_device = daw_chain_add(&track_g->chain, GAIN);

  reloaded_device->data = daw_bridge_data_add(other, blob, blen);
  ((DAW_BRIDGE_DATA *)reloaded_device->data)->fresh = 1;
  char *text = daw_project_text(other, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  const DAW_BRIDGE_DATA *rd =
      reloaded ? reloaded->tracks[0]->chain.devices[0]->data : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"fresh\": true") && rd && rd->fresh &&
                      rd->state_len == blen,
                  "a device never played saved fresh, loaded fresh");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(other);
  daw_project_free(project);
}

/* a file's lane on a plugin not scanned when it's read (a test project,
 * 2026-11-02: a launch with Serum 2 missing from the cache lost its
 * lanes, and a save would have kept them lost): kept by the plugin's id,
 * written back by it, bound once the plugin turns up */
static void test_resolve_lane_by_id(void) {
  const DAW_DEVICE_TYPE *gt = daw_device_type(GAIN);
  if (!gt || !gt->n_params) {
    return;
  }

  char err[256];
  size_t blen;
  const void *blob = gain_state(0.25, &blen);
  const uint32_t at = gt->n_params - 1;
  const uint32_t id = gt->params[at].id;
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *device = daw_chain_add(&track->chain, GAIN);
  device->data = daw_bridge_data_add(project, blob, blen);
  DAW_ENVELOPE *env = daw_env_get(track, DAW_AUTO_DEVICE, device->id, at);

  daw_env_insert(env, 0, 0.5f);
  daw_env_insert(env, DAW_PPQN, 1.0f);
  char *text = daw_project_text(project, NULL, err, sizeof err);

  daw_project_free(project);
  /* the same file on a machine where the plugin isn't scanned yet */
  for (char *str = text; str && (str = strstr(str, "52433A01")); str += 8) {
    memcpy(str, "52433BAD", 8);
  }

  DAW_PROJECT *reloaded =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  free(text);
  DAW_TRACK *qt = reloaded && reloaded->n_tracks ? reloaded->tracks[0] : NULL;
  DAW_DEVICE *ph = qt && qt->chain.n_devices ? qt->chain.devices[0] : NULL;
  DAW_ENVELOPE *qe = qt && qt->n_envs ? qt->envs[0] : NULL;
  DAW_TEST_ASSERT(
      ph && daw_device_missing(ph) && qe && qe->by_id && qe->param == id &&
          qe->device == ph->id && qe->n_points == 2 &&
          !daw_env_info(reloaded, qt, qe, NULL),
      "a placeholder's lane kept by the plugin's id, inert (%s)", err);
  char want[64];
  snprintf(want, sizeof want, "\"param\": %" PRIu32 ", ", id);
  char *again =
      reloaded ? daw_project_text(reloaded, NULL, err, sizeof err) : NULL;

  DAW_TEST_ASSERT(again && strstr(again, want) && !strstr(again, "\"index\""),
                  "saved again: by its id, as it came");
  free(again);
  /* scanned now: the placeholder played, its lane on the parameter */
  DAW_PLUGIN *plugin = ph ? (DAW_PLUGIN *)ph->data : NULL;

  if (plugin) {
    free(plugin->id);
    plugin->id = strdup("C7D1A0E16A2B4C3D9E8F706152433A01");
  }

  DAW_TEST_ASSERT(reloaded && daw_plugins_resolve(reloaded, NULL, 0) == 1 &&
                      !strcmp(qt->chain.devices[0]->type->id, GAIN) &&
                      qe->device == qt->chain.devices[0]->id && !qe->by_id &&
                      qe->param == at && daw_env_info(reloaded, qt, qe, NULL),
                  "resolved: the lane bound by the id to its index (%u)",
                  qe ? qe->param : 0);
  daw_project_free(reloaded);
}

/* the rest a file holds by a placeholder's parameter ids -- a rack's
 * macro and modulator onto it, a learned controller, its picked knobs --
 * kept through a load and a save without the plugin, bound once it's
 * scanned (the lanes' above: read with no parameters to look them up in,
 * they were dropped) */
static void test_resolve_controls_by_id(void) {
  const DAW_DEVICE_TYPE *gt = daw_device_type(GAIN);
  uint32_t at = UINT32_MAX;

  for (uint32_t i = 0; gt && i < gt->n_params; i++) {
    at = at == UINT32_MAX && (gt->params[i].flags & DAW_PARAM_AUTOMATE) &&
                 !(gt->params[i].flags & DAW_PARAM_REBUILD)
             ? i
             : at;
  }

  if (at == UINT32_MAX) {
    return;
  }

  const uint32_t id = gt->params[at].id;
  char err[256];
  size_t blen;
  const void *blob = gain_state(0.25, &blen);
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *track = daw_track_add(project, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *chain = rack ? daw_rack_add_chain(rack, "a") : NULL;
  DAW_DEVICE *device = chain ? daw_chain_add(chain, GAIN) : NULL;

  if (!device) {
    daw_project_free(project);
    return;
  }

  device->data = daw_bridge_data_add(project, blob, blen);
  DAW_MACRO_MAP *mapped = daw_macro_map(project, rack, 2, device, at);
  DAW_MOD_ROUTE *route = daw_mod_route(rack, 1, device, at, 0.5f);
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 3, 74, 0.5f};
  /* the macro's mapping holds the parameter: learned on the rack's knob
   * would be the usual way; a second plugin parameter keeps it simple */
  uint32_t other = UINT32_MAX;

  for (uint32_t i = 0; i < gt->n_params; i++) {
    other = other == UINT32_MAX && i != at &&
                    (gt->params[i].flags & DAW_PARAM_AUTOMATE)
                ? i
                : other;
  }

  DAW_LEARN *learn = other != UINT32_MAX
                         ? daw_learn_set(project, device, other, &cc, NULL)
                         : NULL;
  daw_device_show(device, at, 1);
  DAW_TEST_ASSERT(mapped && route && learn && device->configured &&
                      device->n_shown == 1,
                  "set up: a macro, a route, a controller, a picked knob");
  const uint32_t oid = learn ? gt->params[other].id : 0;
  char *text = daw_project_text(project, NULL, err, sizeof err);

  daw_project_free(project);
  for (char *str = text; str && (str = strstr(str, "52433A01")); str += 8) {
    memcpy(str, "52433BAD", 8);
  }

  DAW_PROJECT *second_project = NULL;
  /* twice: read and saved without the plugin, read again */
  for (int round = 0; round < 2 && text; round++) {
    daw_project_free(second_project);
    second_project = daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0);
    free(text);
    text = second_project && round == 0
               ? daw_project_text(second_project, NULL, err, sizeof err)
               : NULL;
  }

  free(text);
  DAW_DEVICE *reloaded_rack = second_project && second_project->n_tracks &&
                                      second_project->tracks[0]->chain.n_devices
                                  ? second_project->tracks[0]->chain.devices[0]
                                  : NULL;
  DAW_DEVICE *dev = reloaded_rack && reloaded_rack->n_chains &&
                            reloaded_rack->chains[0]->n_devices
                        ? reloaded_rack->chains[0]->devices[0]
                        : NULL;
  DAW_PLUGIN *plugin =
      dev && daw_device_missing(dev) ? (DAW_PLUGIN *)dev->data : NULL;

  DAW_TEST_ASSERT(
      plugin && reloaded_rack->n_maps == 1 && reloaded_rack->maps[0].by_id &&
          reloaded_rack->maps[0].param == id &&
          reloaded_rack->maps[0].device == dev->id &&
          reloaded_rack->maps[0].macro == 2 && reloaded_rack->n_routes == 1 &&
          reloaded_rack->routes[0].by_id &&
          reloaded_rack->routes[0].param == id &&
          reloaded_rack->routes[0].mod == 1 && second_project->n_learn == 1 &&
          second_project->learn[0].by_id &&
          second_project->learn[0].param == oid &&
          second_project->learn[0].device == dev->id && plugin->configured &&
          plugin->n_shown == 1 && plugin->shown[0] == id && !dev->configured,
      "a placeholder's macro, route, controller and knob kept by the "
      "plugin's ids through a save without it (%s)",
      err);
  /* inert meanwhile: a macro turned moves nothing, a controller nothing */
  DAW_TEST_ASSERT(
      second_project && daw_learn_apply(second_project, &cc, NULL, NULL) == 0 &&
          !daw_macro_of(second_project, dev ? dev->id : 0, id, NULL) &&
          !daw_learn_of(second_project, dev ? dev->id : 0, oid),
      "inert until the plugin's there");

  if (plugin) {
    free(plugin->id);
    plugin->id = strdup("C7D1A0E16A2B4C3D9E8F706152433A01");
  }

  DAW_TEST_ASSERT(second_project &&
                      daw_plugins_resolve(second_project, NULL, 0) == 1,
                  "resolved");
  DAW_DEVICE *this_device = reloaded_rack && reloaded_rack->n_chains &&
                                    reloaded_rack->chains[0]->n_devices
                                ? reloaded_rack->chains[0]->devices[0]
                                : NULL;

  DAW_TEST_ASSERT(
      this_device && !strcmp(this_device->type->id, GAIN) &&
          reloaded_rack->n_maps == 1 && !reloaded_rack->maps[0].by_id &&
          reloaded_rack->maps[0].device == this_device->id &&
          reloaded_rack->maps[0].param == at && reloaded_rack->n_routes == 1 &&
          !reloaded_rack->routes[0].by_id &&
          reloaded_rack->routes[0].device == this_device->id &&
          reloaded_rack->routes[0].param == at &&
          reloaded_rack->routes[0].depth == 0.5f &&
          second_project->n_learn == 1 && !second_project->learn[0].by_id &&
          second_project->learn[0].device == this_device->id &&
          second_project->learn[0].param == other && this_device->configured &&
          this_device->n_shown == 1 && this_device->shown[0] == at,
      "bound by the ids to the plugin's indices");
  daw_project_free(second_project);
}

/* a .dawproject from elsewhere: its VST3 (installed here) played with
 * its .vstpreset's state */
static void test_dawproject(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  static const char *XML =
      "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/></Transport>"
      "<Structure><Track id=\"a\" name=\"Vox\" contentType=\"audio\"><Channel>"
      "<Devices><Vst3Plugin deviceName=\"Test Gain\" deviceRole=\"audioFX\" "
      "deviceID=\"C7D1A0E16A2B4C3D9E8F706152433A01\" deviceVendor=\"ctui-daw\">"
      "<State path=\"plugins/gain.vstpreset\"/></Vst3Plugin></Devices>"
      "</Channel></Track></Structure></Project>";
  size_t blen;
  size_t plen;
  const void *blob = gain_state(0.75, &blen);
  void *preset =
      daw_vstpreset_make("C7D1A0E16A2B4C3D9E8F706152433A01", blob, blen, &plen);
  MEMBER members[] = {
      {"project.xml", (const unsigned char *)XML, strlen(XML), 1},
      {"plugins/gain.vstpreset", preset, plen, 0}};
  char zip[600];
  char work[600];
  char cache[600];
  char err[256];
  char *report = NULL;

  snprintf(zip, sizeof zip, "%s/song.dawproject", dir);
  snprintf(work, sizeof work, "%s/work", dir);
  snprintf(cache, sizeof cache, "%s/clips", dir);
  zip_write(zip, members, 2, 0, "");
  free(preset);
  DAW_PROJECT *project = daw_dawproject_import(zip, 48000, work, cache, 0,
                                               &report, err, sizeof err);
  free(report);
  DAW_DEVICE *device =
      project && project->n_tracks && project->tracks[0]->chain.n_devices
          ? project->tracks[0]->chain.devices[0]
          : NULL;

  DAW_TEST_ASSERT(device && daw_device_missing(device),
                  "imported: a placeholder (%s)", err);
  DAW_TEST_ASSERT(
      project && daw_plugins_resolve(project, NULL, 0) == 1 &&
          !strcmp(project->tracks[0]->chain.devices[0]->type->id, GAIN),
      "installed here: played");
  device = project ? project->tracks[0]->chain.devices[0] : NULL;
  const DAW_BRIDGE_DATA *data = device ? device->data : NULL;

  DAW_TEST_ASSERT(data && data->fresh && data->state_len == blen &&
                      !memcmp(data->state, blob, blen),
                  "its state the preset's chunks");
  daw_project_free(project);
}

/* d6d: an editor's edit by the plugin's id as a knob's value; the values
 * read back after a preset of the plugin's own */
static void test_edits(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }

  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *plan;
  DAW_DEVICE *device;
  DAW_PROJECT *project = gain_project(&host, &plan, &device);
  uint32_t index = 99;
  float plain = -1;

  DAW_TEST_ASSERT(daw_plugins_param(device, 0, 0.35, &index, &plain) &&
                      index == 0 && fabsf(plain - 0.35f) < 1e-6f,
                  "the plugin's Gain at 0.35: knob 0 at 0.35");
  DAW_TEST_ASSERT(daw_plugins_param(device, 1, 0.9, &index, &plain) &&
                      index == 1 && plain == 1.0f,
                  "a switch's normalized value as its step");
  DAW_TEST_ASSERT(!daw_plugins_param(device, 777, 0.5, &index, &plain),
                  "an id it hasn't: none");
  /* the plugin's value moved under the model (the DAW's change in a
   * block, as a preset would): read back */
  void *state = (void *)daw_plan_state(plan, device->id);
  static float io[512 * 2];
  DAW_PARAM_AT param_at = {0, 0, 0.7f};
  DAW_PROCESS proc = {io, 512,  NULL, 0,    &param_at, 1, NULL, NULL,
                      0,  NULL, 0,    NULL, NULL,      0, NULL};
  DAW_TRANSPORT transport = {48000, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,     0, 4, 0.0, NULL,  0, 0};

  proc.transport = &transport;
  device->type->process(state, &proc);
  device->params[0] = 0.2f;
  DAW_TEST_ASSERT(daw_plugins_reread(device, plan) &&
                      fabsf(device->params[0] - 0.7f) < 1e-6f,
                  "its values read back into the model (%g)",
                  device->params[0]);
  daw_plan_free(plan);
  daw_project_free(project);
}

/* the peak of the next `count` blocks of 512 (playing from *pos) */
static float blocks(DAW_PLAN *plan, const DAW_PROJECT *project, int64_t *pos,
                    int count) {
  static float out[512 * 2];
  float peak = 0;

  for (int b = 0; b < count; b++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &project->tempo, project->rate, *pos, 1);
    daw_plan_process(plan, out, 512, &transport);
    *pos += 512;

    for (size_t i = 0; i < 512 * 2; i++) {
      peak = fabsf(out[i]) > peak ? fabsf(out[i]) : peak;
    }
  }

  return peak;
}

/* d6e: live MIDI controllers to a plugin through its IMidiMapping -- the
 * sine's CC 7 and pitch bend move its volume stand-in, never sent from
 * the model, sent as a block's change; a bend at rest heard as half */
static void test_controllers(void) {
  const DAW_DEVICE_TYPE *type = daw_device_type(SINE);
  if (!type) {
    return;
  }

  DAW_TEST_ASSERT(type->midi_param && type->midi_param(type, 7) == 2 &&
                      type->midi_param(type, DAW_CTL_BEND) == 2 &&
                      type->midi_param(type, 1) == -1 &&
                      !daw_device_type(GAIN)->midi_param,
                  "its IMidiMapping as the type's: CC 7 and bend its "
                  "stand-in, the wheel nothing; the gain none");
  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 64 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "s", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *device = daw_chain_add(&track->chain, SINE);
  device->data = daw_bridge_data_add(project, NULL, 0);
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  char err[256];
  DAW_PLAN *plan = daw_plan_build_host(project, NULL, &host, err, sizeof err);
  daw_plugins_adopt(project, plan);
  int64_t pos = 0;
  daw_plan_start(plan);
  const DAW_NOTE_EVENT on = {1, 69, 1.0f, 0}; /* held through */

  daw_plan_note(plan, 0, &on);
  blocks(plan, project, &pos, 2);
  const float full = blocks(plan, project, &pos, 4);
  daw_plan_ctl(
      plan, 0,
      &(DAW_CTL_EVENT){.kind = DAW_EV_CC, .number = 7, .value = 0.25f});
  const float quarter = blocks(plan, project, &pos, 4);
  daw_plan_ctl(plan, 0, &(DAW_CTL_EVENT){.kind = DAW_EV_BEND});
  const float half = blocks(plan, project, &pos, 4);

  DAW_TEST_ASSERT(full > 0.1f && fabsf(quarter / full - 0.25f) < 0.01f,
                  "CC 7 at 0.25: a quarter as loud (%.3f of %.3f)", quarter,
                  full);
  DAW_TEST_ASSERT(fabsf(half / full - 0.5f) < 0.01f,
                  "a bend at rest: its stand-in at 0.5, half as loud (%.3f)",
                  half);
  void *state = (void *)daw_plan_state(plan, device->id);
  float plain[6] = {0}; /* the sine's parameters */

  DAW_TEST_ASSERT(
      state && daw_vst3_bridge_get_params(daw_bridge_of(state), type, plain) &&
          fabsf(plain[2] - 0.5f) < 1e-6f && device->params[2] == 0.0f,
      "the controller told it (%g); the model's untouched", plain[2]);
  daw_plan_free(plan);
  daw_project_free(project);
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
  test_vstpreset();
  test_resolve();
  test_resolve_lane_by_id();
  test_resolve_controls_by_id();
  test_dawproject();
  test_edits();
  test_controllers();
  daw_plugins_fini();

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
