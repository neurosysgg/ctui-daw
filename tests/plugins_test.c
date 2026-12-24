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
  DAW_OS_DIR *dp = daw_os_opendir(path);
  const DAW_OS_DIRENT *e;
  int n = 0;
  while (dp && (e = daw_os_readdir(dp))) {
    if (strstr(e->d_name, ".vst3state")) {
      n++;
      snprintf(last, cap, "%s", e->d_name);
    }
  }
  if (dp) {
    daw_os_closedir(dp);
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

  /* a state since replaced: the old file stays for project.json.bak, one
   * save more and nothing names it */
  ((unsigned char *)bd->state)[0] ^= 0xff;
  char again[300];
  DAW_TEST_ASSERT(daw_project_save(p, pdir, err, sizeof err) &&
                      state_files(pdir, again, sizeof again) == 2,
                  "saved again: the new state file, the .bak's still there");
  DAW_TEST_ASSERT(daw_project_save(p, pdir, err, sizeof err) &&
                      state_files(pdir, again, sizeof again) == 1 &&
                      strcmp(again, name),
                  "and again: one state file, the new one");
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
  daw_test_kill(pid);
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

/* the gain's state: its gain and bypass (doubles), no controller's */
static void *gain_state(double gain, size_t *len) {
  static unsigned char b[24];
  uint32_t cl = 16, tl = 0;
  double v[2] = {gain, 0};
  memcpy(b, &cl, 4);
  memcpy(b + 4, v, 16);
  memcpy(b + 20, &tl, 4);
  *len = sizeof b;
  return b;
}

static void test_vstpreset(void) {
  size_t blen, plen, rlen;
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
  for (size_t n = 0; preset && n < plen; n++) {
    void *b = malloc(n ? n : 1);
    memcpy(b, preset, n);
    void *out = NULL;
    size_t ol;
    if (daw_vstpreset_read(b, n, NULL, &out, &ol)) {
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
  char path[600], err[256], report[512] = "";
  size_t blen, plen;
  const void *blob = gain_state(0.25, &blen);
  void *preset =
      daw_vstpreset_make("C7D1A0E16A2B4C3D9E8F706152433A01", blob, blen, &plen);
  snprintf(path, sizeof path, "%s/gain.vstpreset", dir);
  daw_file_write(path, preset, plen, err, sizeof err);
  free(preset);

  DAW_PROJECT *p = daw_project_new(48000);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "g", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *side = daw_track_add(p, "s", DAW_TRACK_AUDIO, -1);
  /* a .dawproject's: its id written its own way, its state a preset */
  DAW_PLUGIN *pl = daw_plugin_add(p, "vst3", "Test Gain", "ctui-daw",
                                  "{c7d1a0e1-6a2b4c3d-9e8f7061-52433a01}");
  pl->state = strdup(path);
  DAW_DEVICE *ph = daw_chain_add(&t->chain, "daw.missing");
  ph->data = pl;
  ph->bypass = 1;
  ph->input[1] = (DAW_ROUTE){side->id, DAW_TAP_POST_FX};
  /* a lane on it by the parameter's index (an .flp's, fl3) */
  DAW_ENVELOPE *lane = daw_env_get(t, DAW_AUTO_DEVICE, ph->id, 0);
  daw_env_insert(lane, 0, 0.5f);
  /* one not installed, one in a rack, one whose state won't read */
  DAW_PLUGIN *gone = daw_plugin_add(p, "vst3", "Nowhere", "",
                                    "00000000000000000000000000000BAD");
  daw_chain_add(&t->chain, "daw.missing")->data = gone;
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *rc = rack ? daw_rack_add_chain(rack, "c") : NULL;
  DAW_PLUGIN *in = daw_plugin_add(p, "vst3", "Test Gain", "",
                                  "C7D1A0E16A2B4C3D9E8F706152433A01");
  in->state = strdup("/nonexistent.vstpreset");
  if (rc) {
    daw_chain_add(rc, "daw.missing")->data = in;
  }
  DAW_TEST_ASSERT(daw_plugins_resolve(p, report, sizeof report) == 2,
                  "two placeholders installed now played");
  DAW_DEVICE *d = t->chain.devices[0];
  DAW_TEST_ASSERT(!strcmp(d->type->id, GAIN) && d->bypass &&
                      d->input[1].track == side->id &&
                      daw_device_missing(t->chain.devices[1]) && rc &&
                      !strcmp(rc->devices[0]->type->id, GAIN),
                  "in place, its bypass and sidechain kept; the one not "
                  "here still a placeholder; the rack's too");
  DAW_TEST_ASSERT(lane->device == d->id && lane->param == 0 &&
                      daw_env_info(p, t, lane, NULL),
                  "its lane moved onto the plugin, its parameter by the "
                  "index");
  DAW_TEST_ASSERT(strstr(report, "Test Gain: its state won't read"),
                  "a state that won't read reported (%s)", report);
  const DAW_BRIDGE_DATA *bd = d->data;
  DAW_TEST_ASSERT(bd && bd->fresh && bd->state_len == blen,
                  "fresh, with the preset's state");
  int gi = -1;
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    gi = gi < 0 && !strcmp(d->type->params[i].name, "Gain") ? (int)i : gi;
  }
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  d->bypass = 0; /* a bypassed device has no instance to read */
  DAW_PLAN *plan = daw_plan_build_host(p, NULL, &host, err, sizeof err);
  daw_plugins_adopt(p, plan);
  DAW_TEST_ASSERT(gi >= 0 && fabsf(d->params[gi] - 0.25f) < 1e-6f,
                  "its gain the preset's, read back (%g)",
                  gi >= 0 ? d->params[gi] : -1.0);
  daw_plan_free(plan);

  /* saved before it ever played: fresh in the file, so the next load
   * reads its values back again instead of sending the scan's */
  DAW_PROJECT *q = daw_project_new(48000);
  DAW_TRACK *qt = daw_track_add(q, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *qd = daw_chain_add(&qt->chain, GAIN);
  qd->data = daw_bridge_data_add(q, blob, blen);
  ((DAW_BRIDGE_DATA *)qd->data)->fresh = 1;
  char *text = daw_project_text(q, NULL, err, sizeof err);
  DAW_PROJECT *r =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  const DAW_BRIDGE_DATA *rd = r ? r->tracks[0]->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"fresh\": true") && rd && rd->fresh &&
                      rd->state_len == blen,
                  "a device never played saved fresh, loaded fresh");
  free(text);
  daw_project_free(r);
  daw_project_free(q);
  daw_project_free(p);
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
  const uint32_t at = gt->n_params - 1, id = gt->params[at].id;
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, GAIN);
  d->data = daw_bridge_data_add(p, blob, blen);
  DAW_ENVELOPE *e = daw_env_get(t, DAW_AUTO_DEVICE, d->id, at);
  daw_env_insert(e, 0, 0.5f);
  daw_env_insert(e, DAW_PPQN, 1.0f);
  char *text = daw_project_text(p, NULL, err, sizeof err);
  daw_project_free(p);
  /* the same file on a machine where the plugin isn't scanned yet */
  for (char *s = text; s && (s = strstr(s, "52433A01")); s += 8) {
    memcpy(s, "52433BAD", 8);
  }
  DAW_PROJECT *q =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  free(text);
  DAW_TRACK *qt = q && q->n_tracks ? q->tracks[0] : NULL;
  DAW_DEVICE *ph = qt && qt->chain.n_devices ? qt->chain.devices[0] : NULL;
  DAW_ENVELOPE *qe = qt && qt->n_envs ? qt->envs[0] : NULL;
  DAW_TEST_ASSERT(ph && daw_device_missing(ph) && qe && qe->by_id &&
                      qe->param == id && qe->device == ph->id &&
                      qe->n_points == 2 && !daw_env_info(q, qt, qe, NULL),
                  "a placeholder's lane kept by the plugin's id, inert (%s)",
                  err);
  char want[64];
  snprintf(want, sizeof want, "\"param\": %" PRIu32 ", ", id);
  char *again = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  DAW_TEST_ASSERT(again && strstr(again, want) && !strstr(again, "\"index\""),
                  "saved again: by its id, as it came");
  free(again);
  /* scanned now: the placeholder played, its lane on the parameter */
  DAW_PLUGIN *pl = ph ? (DAW_PLUGIN *)ph->data : NULL;
  if (pl) {
    free(pl->id);
    pl->id = strdup("C7D1A0E16A2B4C3D9E8F706152433A01");
  }
  DAW_TEST_ASSERT(q && daw_plugins_resolve(q, NULL, 0) == 1 &&
                      !strcmp(qt->chain.devices[0]->type->id, GAIN) &&
                      qe->device == qt->chain.devices[0]->id && !qe->by_id &&
                      qe->param == at && daw_env_info(q, qt, qe, NULL),
                  "resolved: the lane bound by the id to its index (%u)",
                  qe ? qe->param : 0);
  daw_project_free(q);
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
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "g", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *ch = rack ? daw_rack_add_chain(rack, "a") : NULL;
  DAW_DEVICE *d = ch ? daw_chain_add(ch, GAIN) : NULL;
  if (!d) {
    daw_project_free(p);
    return;
  }
  d->data = daw_bridge_data_add(p, blob, blen);
  DAW_MACRO_MAP *m = daw_macro_map(p, rack, 2, d, at);
  DAW_MOD_ROUTE *r = daw_mod_route(rack, 1, d, at, 0.5f);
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
  DAW_LEARN *l =
      other != UINT32_MAX ? daw_learn_set(p, d, other, &cc, NULL) : NULL;
  daw_device_show(d, at, 1);
  DAW_TEST_ASSERT(m && r && l && d->configured && d->n_shown == 1,
                  "set up: a macro, a route, a controller, a picked knob");
  const uint32_t oid = l ? gt->params[other].id : 0;
  char *text = daw_project_text(p, NULL, err, sizeof err);
  daw_project_free(p);
  for (char *s = text; s && (s = strstr(s, "52433A01")); s += 8) {
    memcpy(s, "52433BAD", 8);
  }
  DAW_PROJECT *q = NULL;
  /* twice: read and saved without the plugin, read again */
  for (int round = 0; round < 2 && text; round++) {
    daw_project_free(q);
    q = daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0);
    free(text);
    text = q && round == 0 ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  }
  free(text);
  DAW_DEVICE *qr = q && q->n_tracks && q->tracks[0]->chain.n_devices
                       ? q->tracks[0]->chain.devices[0]
                       : NULL;
  DAW_DEVICE *ph = qr && qr->n_chains && qr->chains[0]->n_devices
                       ? qr->chains[0]->devices[0]
                       : NULL;
  DAW_PLUGIN *pl = ph && daw_device_missing(ph) ? (DAW_PLUGIN *)ph->data : NULL;
  DAW_TEST_ASSERT(
      pl && qr->n_maps == 1 && qr->maps[0].by_id && qr->maps[0].param == id &&
          qr->maps[0].device == ph->id && qr->maps[0].macro == 2 &&
          qr->n_routes == 1 && qr->routes[0].by_id &&
          qr->routes[0].param == id && qr->routes[0].mod == 1 &&
          q->n_learn == 1 && q->learn[0].by_id && q->learn[0].param == oid &&
          q->learn[0].device == ph->id && pl->configured && pl->n_shown == 1 &&
          pl->shown[0] == id && !ph->configured,
      "a placeholder's macro, route, controller and knob kept by the "
      "plugin's ids through a save without it (%s)",
      err);
  /* inert meanwhile: a macro turned moves nothing, a controller nothing */
  DAW_TEST_ASSERT(q && daw_learn_apply(q, &cc, NULL, NULL) == 0 &&
                      !daw_macro_of(q, ph ? ph->id : 0, id, NULL) &&
                      !daw_learn_of(q, ph ? ph->id : 0, oid),
                  "inert until the plugin's there");
  if (pl) {
    free(pl->id);
    pl->id = strdup("C7D1A0E16A2B4C3D9E8F706152433A01");
  }
  DAW_TEST_ASSERT(q && daw_plugins_resolve(q, NULL, 0) == 1, "resolved");
  DAW_DEVICE *g = qr && qr->n_chains && qr->chains[0]->n_devices
                      ? qr->chains[0]->devices[0]
                      : NULL;
  DAW_TEST_ASSERT(g && !strcmp(g->type->id, GAIN) && qr->n_maps == 1 &&
                      !qr->maps[0].by_id && qr->maps[0].device == g->id &&
                      qr->maps[0].param == at && qr->n_routes == 1 &&
                      !qr->routes[0].by_id && qr->routes[0].device == g->id &&
                      qr->routes[0].param == at &&
                      qr->routes[0].depth == 0.5f && q->n_learn == 1 &&
                      !q->learn[0].by_id && q->learn[0].device == g->id &&
                      q->learn[0].param == other && g->configured &&
                      g->n_shown == 1 && g->shown[0] == at,
                  "bound by the ids to the plugin's indices");
  daw_project_free(q);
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
  size_t blen, plen;
  const void *blob = gain_state(0.75, &blen);
  void *preset =
      daw_vstpreset_make("C7D1A0E16A2B4C3D9E8F706152433A01", blob, blen, &plen);
  MEMBER m[] = {{"project.xml", (const unsigned char *)XML, strlen(XML), 1},
                {"plugins/gain.vstpreset", preset, plen, 0}};
  char zip[600], work[600], cache[600], err[256], *report = NULL;
  snprintf(zip, sizeof zip, "%s/song.dawproject", dir);
  snprintf(work, sizeof work, "%s/work", dir);
  snprintf(cache, sizeof cache, "%s/clips", dir);
  zip_write(zip, m, 2, 0, "");
  free(preset);
  DAW_PROJECT *p = daw_dawproject_import(zip, 48000, work, cache, 0, &report,
                                         err, sizeof err);
  free(report);
  DAW_DEVICE *d = p && p->n_tracks && p->tracks[0]->chain.n_devices
                      ? p->tracks[0]->chain.devices[0]
                      : NULL;
  DAW_TEST_ASSERT(d && daw_device_missing(d), "imported: a placeholder (%s)",
                  err);
  DAW_TEST_ASSERT(p && daw_plugins_resolve(p, NULL, 0) == 1 &&
                      !strcmp(p->tracks[0]->chain.devices[0]->type->id, GAIN),
                  "installed here: played");
  d = p ? p->tracks[0]->chain.devices[0] : NULL;
  const DAW_BRIDGE_DATA *bd = d ? d->data : NULL;
  DAW_TEST_ASSERT(bd && bd->fresh && bd->state_len == blen &&
                      !memcmp(bd->state, blob, blen),
                  "its state the preset's chunks");
  daw_project_free(p);
}

/* d6d: an editor's edit by the plugin's id as a knob's value; the values
 * read back after a preset of the plugin's own */
static void test_edits(void) {
  if (!daw_device_type(GAIN)) {
    return;
  }
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  DAW_PLAN *pl;
  DAW_DEVICE *d;
  DAW_PROJECT *p = gain_project(&host, &pl, &d);
  uint32_t index = 99;
  float plain = -1;
  DAW_TEST_ASSERT(daw_plugins_param(d, 0, 0.35, &index, &plain) && index == 0 &&
                      fabsf(plain - 0.35f) < 1e-6f,
                  "the plugin's Gain at 0.35: knob 0 at 0.35");
  DAW_TEST_ASSERT(daw_plugins_param(d, 1, 0.9, &index, &plain) && index == 1 &&
                      plain == 1.0f,
                  "a switch's normalized value as its step");
  DAW_TEST_ASSERT(!daw_plugins_param(d, 777, 0.5, &index, &plain),
                  "an id it hasn't: none");
  /* the plugin's value moved under the model (the DAW's change in a
   * block, as a preset would): read back */
  void *st = (void *)daw_plan_state(pl, d->id);
  static float io[512 * 2];
  DAW_PARAM_AT pa = {0, 0, 0.7f};
  DAW_PROCESS pr = {io, 512,  NULL, 0,    &pa,  1, NULL, NULL,
                    0,  NULL, 0,    NULL, NULL, 0, NULL};
  DAW_TRANSPORT tr = {48000, 1, 0, 0.0, 120.0, 4, 0, 0,
                      0,     0, 4, 0.0, NULL,  0, 0};
  pr.transport = &tr;
  d->type->process(st, &pr);
  d->params[0] = 0.2f;
  DAW_TEST_ASSERT(daw_plugins_reread(d, pl) &&
                      fabsf(d->params[0] - 0.7f) < 1e-6f,
                  "its values read back into the model (%g)", d->params[0]);
  daw_plan_free(pl);
  daw_project_free(p);
}

/* the peak of the next n blocks of 512 (playing from *pos) */
static float blocks(DAW_PLAN *pl, const DAW_PROJECT *p, int64_t *pos, int n) {
  static float out[512 * 2];
  float peak = 0;
  for (int b = 0; b < n; b++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &p->tempo, p->rate, *pos, 1);
    daw_plan_process(pl, out, 512, &tr);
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
  const DAW_DEVICE_TYPE *t = daw_device_type(SINE);
  if (!t) {
    return;
  }
  DAW_TEST_ASSERT(t->midi_param && t->midi_param(t, 7) == 2 &&
                      t->midi_param(t, DAW_CTL_BEND) == 2 &&
                      t->midi_param(t, 1) == -1 &&
                      !daw_device_type(GAIN)->midi_param,
                  "its IMidiMapping as the type's: CC 7 and bend its "
                  "stand-in, the wheel nothing; the gain none");
  DAW_PROJECT *p = daw_project_new(48000);
  p->length = 64 * DAW_PPQN;
  DAW_TRACK *tr0 = daw_track_add(p, "s", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&tr0->chain, SINE);
  d->data = daw_bridge_data_add(p, NULL, 0);
  DAW_HOST host = {0};
  daw_plugins_bridge(&host, 1);
  char err[256];
  DAW_PLAN *pl = daw_plan_build_host(p, NULL, &host, err, sizeof err);
  daw_plugins_adopt(p, pl);
  int64_t pos = 0;
  daw_plan_start(pl);
  const DAW_NOTE_EVENT on = {1, 69, 1.0f, 0}; /* held through */
  daw_plan_note(pl, 0, &on);
  blocks(pl, p, &pos, 2);
  const float full = blocks(pl, p, &pos, 4);
  daw_plan_ctl(
      pl, 0, &(DAW_CTL_EVENT){.kind = DAW_EV_CC, .number = 7, .value = 0.25f});
  const float quarter = blocks(pl, p, &pos, 4);
  daw_plan_ctl(pl, 0, &(DAW_CTL_EVENT){.kind = DAW_EV_BEND});
  const float half = blocks(pl, p, &pos, 4);
  DAW_TEST_ASSERT(full > 0.1f && fabsf(quarter / full - 0.25f) < 0.01f,
                  "CC 7 at 0.25: a quarter as loud (%.3f of %.3f)", quarter,
                  full);
  DAW_TEST_ASSERT(fabsf(half / full - 0.5f) < 0.01f,
                  "a bend at rest: its stand-in at 0.5, half as loud (%.3f)",
                  half);
  void *st = (void *)daw_plan_state(pl, d->id);
  float plain[6] = {0}; /* the sine's parameters */
  DAW_TEST_ASSERT(
      st && daw_vst3_bridge_get_params(daw_bridge_of(st), t, plain) &&
          fabsf(plain[2] - 0.5f) < 1e-6f && d->params[2] == 0.0f,
      "the controller told it (%g); the model's untouched", plain[2]);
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
