/* The project file (d3a, import/project.h): a project written and read
 * back to the same text -- tracks, groups, clips and notes, the tempo
 * map, devices and racks, sidechains, learned controllers -- and
 * rendering the same bits; saved as a folder, its single files copied
 * into samples/ once, still playing once the folder's moved; what's
 * missing loading with a warning, what's broken refused. */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/bridge.h"
#include "engine/control.h"
#include "engine/edit.h"
#include "engine/modulator.h"
#include "engine/render.h"
#include "engine/scale.h"
#include "import/audio_clip.h"
#include "import/autosave.h"
#include "import/files.h"
#include "import/folder.h"
#include "import/library.h"
#include "import/preset.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "import/utrk.h"
#include "ui/arrange/arrange.h"
#include "wav_fixture.h"

#define RATE 48000

static char *text_of(const DAW_PROJECT *p, const char *dir) {
  char err[256];
  char *t = daw_project_text(p, dir, err, sizeof err);
  if (!t) {
    printf("    (%s)\n", err);
  }
  return t;
}

static DAW_PROJECT *parse(const char *text, const char *dir, char *warn,
                          size_t warnlen) {
  char err[256];
  DAW_PROJECT *p =
      daw_project_parse(text, dir, 0, err, sizeof err, warn, warnlen);
  if (!p) {
    printf("    (%s)\n", err);
  }
  return p;
}

/* the whole render (a second of tail), as floats; NULL on failure */
static float *render(const DAW_PROJECT *p, size_t *n) {
  DAW_RENDER r;
  char err[256];
  *n = 0;
  if (!daw_render_open(&r, p, 1000, err, sizeof err)) {
    printf("    render: %s\n", err);
    return NULL;
  }
  size_t cap = 1 << 16, got;
  float *all = malloc(cap * 2 * sizeof(float));
  float buf[2 * 1024];
  while (all && (got = daw_render_next(&r, buf, 1024)) > 0) {
    if (*n + got > cap) {
      cap *= 2;
      float *a = realloc(all, cap * 2 * sizeof(float));
      if (!a) {
        free(all);
        all = NULL;
        break;
      }
      all = a;
    }
    memcpy(all + *n * 2, buf, got * 2 * sizeof(float));
    *n += got;
  }
  daw_render_close(&r);
  return all;
}

/* a and b render the same frames, to the bit */
static int same_render(const DAW_PROJECT *a, const DAW_PROJECT *b) {
  size_t na, nb;
  float *x = render(a, &na), *y = render(b, &nb);
  int same =
      x && y && na == nb && na > 0 && !memcmp(x, y, na * 2 * sizeof(float));
  free(x);
  free(y);
  return same;
}

static int exists(const char *path) {
  struct stat st;
  return !stat(path, &st);
}

static void test_golden(const char *name) {
  char path[256], err[256], warn[512];
  snprintf(path, sizeof path, "data/utrk/%s.utrk", name);
  DAW_PROJECT *p = daw_utrk_import(path, err, sizeof err, warn, sizeof warn);
  char *t1 = p ? text_of(p, NULL) : NULL;
  DAW_PROJECT *q = t1 ? parse(t1, NULL, warn, sizeof warn) : NULL;
  char *t2 = q ? text_of(q, NULL) : NULL;
  DAW_TEST_ASSERT(t1 && t2 && !strcmp(t1, t2) && !warn[0],
                  "%s: its text read back writes the same text", name);
  DAW_TEST_ASSERT(q && same_render(p, q),
                  "%s: read back, it renders the same bits", name);
  free(t1);
  free(t2);
  daw_project_free(q);
  daw_project_free(p);
}

static void test_folder(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char dir[512], moved[512], file[600], err[256], warn[512];
  snprintf(dir, sizeof dir, "%s/Song", tmp);
  snprintf(moved, sizeof moved, "%s/Elsewhere", tmp);
  DAW_PROJECT *p = daw_utrk_import("data/utrk/fixture.utrk", err, sizeof err,
                                   warn, sizeof warn);
  int saved = p && daw_project_save(p, dir, err, sizeof err);
  snprintf(file, sizeof file, "%s/project.json", dir);
  DAW_TEST_ASSERT(saved && exists(file), "saved as Song/project.json (%s)",
                  saved ? "" : err);
  snprintf(file, sizeof file, "%s/samples/kick.wav", dir);
  DAW_TEST_ASSERT(exists(file), "the tracker voice's sample copied into "
                                "Song/samples/");
  char inside[600];
  snprintf(inside, sizeof inside, "%s/project.json", dir);
  DAW_PROJECT *q =
      daw_project_load(inside, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(q && !warn[0] && same_render(p, q),
                  "loaded from its project.json: the same bits");
  char *a = text_of(p, dir), *b = q ? text_of(q, dir) : NULL;
  DAW_TEST_ASSERT(a && b && !strcmp(a, b) && strstr(a, "\"samples/kick.wav\""),
                  "its sample named relative to the folder, the same text "
                  "from the copy as from the original");
  free(a);
  free(b);
  /* saved again: the copy there already is the same file */
  saved = q && daw_project_save(q, dir, err, sizeof err);
  snprintf(file, sizeof file, "%s/samples/kick-2.wav", dir);
  DAW_TEST_ASSERT(saved && !exists(file), "saved again: no second copy");
  daw_project_free(q);
  /* the folder moved: it still plays */
  q = rename(dir, moved)
          ? NULL
          : daw_project_load(moved, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(q && !warn[0] && same_render(p, q),
                  "the folder moved and loaded by its name: the same bits");
  daw_project_free(q);
  /* another file of the same name: a copy of its own */
  snprintf(file, sizeof file, "%s/samples/kick.wav", moved);
  FILE *f = fopen(file, "wb");
  if (f) {
    fputs("not that kick", f);
    fclose(f);
  }
  saved = daw_project_save(p, moved, err, sizeof err);
  snprintf(file, sizeof file, "%s/samples/kick-2.wav", moved);
  DAW_TEST_ASSERT(saved && exists(file),
                  "a different kick.wav there: copied as kick-2.wav");
  daw_project_free(p);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

/* everything the model has, once */
static DAW_PROJECT *everything(const char *wav) {
  DAW_PROJECT *p = daw_project_new(RATE);
  daw_tempo_map_set_meter(&p->tempo, 4 * 4 * DAW_PPQN,
                          daw_tempo_bpm(90500, RATE), 7, 8);
  daw_tempo_map_set_ramp(&p->tempo, 0, 1);
  p->tempo_lane = 1;
  p->reduced_latency = 1;
  p->length = 12 * 4 * DAW_PPQN;
  DAW_TRACK *grp = daw_track_add(p, "Drums \"bus\"", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(p, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  char err[256];
  DAW_KEYMAP *k = daw_folder_single(p, wav, 0, 1, err, sizeof err);
  daw_sampler_add(&kick->chain, k);
  kick->chain.mixer.volume = 0.7f;
  kick->chain.mixer.pan = -0.25f;
  grp->chain.mixer.solo = 1;
  daw_chain_add(&grp->chain, "daw.saturator");
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *syn = daw_chain_add(daw_rack_add_chain(rack, "saw"), "daw.synth");
  daw_device_set(syn, "cutoff", 812.25f);
  DAW_DEVICE *comp = daw_chain_add(&bass->chain, "daw.compressor");
  daw_device_route(comp, 1, kick, DAW_TAP_POST_MIXER);
  comp->bypass = 1;
  daw_macro_map(p, rack, 2, syn, (uint32_t)daw_param_index(syn->type, "res"));
  /* its modulators (d13): an LFO drawn by points onto the cutoff, an
   * envelope's slopes */
  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = DAW_MOD_DRAWN;
  const float pts[] = {3,    0.0f, -1.0f, 0.5f,  0.25f,
                       1.0f, 0.0f, 0.5f,  -0.5f, -0.25f};
  memcpy(&rack->params[DAW_RACK_MOD(0, DAW_MOD_POINTS)], pts, sizeof pts);
  daw_mod_route(rack, 0, syn, (uint32_t)daw_param_index(syn->type, "cutoff"),
                0.3f);
  rack->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_ENV;
  rack->params[DAW_RACK_MOD(1, DAW_MOD_D_SLOPE)] = -0.75f;
  p->loop[0] = 4 * DAW_PPQN;
  p->loop[1] = 12 * DAW_PPQN;
  p->looping = 1;
  daw_chain_add(&p->master, "daw.limiter");
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 3, 74, 0.5f, 0, 0, NULL};
  DAW_LEARN *l = daw_learn_set(
      p, syn, (uint32_t)daw_param_index(syn->type, "cutoff"), &cc, NULL);
  l->min = 400.0f;
  DAW_CLIP *c = daw_clip_add(kick, 0, 4 * DAW_PPQN);
  for (int i = 0; i < 4; i++) {
    daw_clip_note(c, i * DAW_PPQN, DAW_PPQN / 2, 36, 0.8f);
  }
  c = daw_clip_add(bass, 2 * 4 * DAW_PPQN, 8 * DAW_PPQN);
  daw_clip_note(c, 0, 3 * DAW_PPQN, 33, 1.0f);
  daw_clip_note(c, 4 * DAW_PPQN, 2 * DAW_PPQN, 45, 0.33f);
  return p;
}

static void test_everything(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char wav[512], dir[512], err[256], warn[512];
  snprintf(wav, sizeof wav, "%s/Kick.wav", tmp);
  fx_wav(wav, RATE, RATE / 8, 55.0, 0.6, -1);
  snprintf(dir, sizeof dir, "%s/All", tmp);
  DAW_PROJECT *p = everything(wav);
  char *a = text_of(p, NULL);
  DAW_PROJECT *q = a ? parse(a, NULL, warn, sizeof warn) : NULL;
  char *b = q ? text_of(q, NULL) : NULL;
  DAW_TEST_ASSERT(a && b && !strcmp(a, b),
                  "groups, clips, notes, the tempo map, racks, a macro, a "
                  "sidechain, a learned controller: the same text back");
  DAW_TEST_ASSERT(
      q && q->tempo.n == p->tempo.n && q->tempo.segs[0].ramp && q->tempo_lane &&
          q->reduced_latency &&
          daw_tempo_map_next(&q->tempo, q->tempo.segs) ==
              &q->tempo.segs[q->tempo.n - 1] &&
          q->tempo.segs[q->tempo.n - 1].beats_per_bar == 7 &&
          q->tempo.segs[q->tempo.n - 1].beat_unit == 8 &&
          q->tempo.segs[0].beat_unit == 4 && q->tracks[1]->parent == 0 &&
          q->tracks[0]->kind == DAW_TRACK_GROUP &&
          !strcmp(q->tracks[0]->name, "Drums \"bus\""),
      "the tempo ramping to its second point, in 7/8; the kick in its group");
  DAW_DEVICE *comp = q ? q->tracks[2]->chain.devices[1] : NULL;
  DAW_TEST_ASSERT(comp && comp->input[1].track == q->tracks[1]->id &&
                      comp->input[1].tap == DAW_TAP_POST_MIXER && comp->bypass,
                  "the compressor keyed by the kick's new id, after its mixer");
  DAW_DEVICE *syn =
      q ? q->tracks[2]->chain.devices[0]->chains[0]->devices[0] : NULL;
  DAW_TEST_ASSERT(syn && q->n_learn == 1 && q->learn[0].device == syn->id &&
                      q->learn[0].channel == 3 && q->learn[0].number == 74 &&
                      q->learn[0].min == 400.0f &&
                      daw_macro_of(q, syn->id,
                                   (uint32_t)daw_param_index(syn->type, "res"),
                                   NULL),
                  "CC 74 on channel 4 learned onto the new synth's cutoff, its "
                  "resonance on a macro");
  const DAW_DEVICE *qr = q ? q->tracks[2]->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(qr && qr->n_routes == 1 &&
                      qr->params[DAW_RACK_MOD(0, DAW_MOD_POINTS)] == 3.0f &&
                      qr->params[DAW_RACK_MOD(0, DAW_MOD_POINTS) + 9] ==
                          -0.25f &&
                      qr->params[DAW_RACK_MOD(1, DAW_MOD_D_SLOPE)] == -0.75f,
                  "the rack's drawn LFO's points, its envelope's slope");
  DAW_TEST_ASSERT(q && q->loop[0] == 4 * DAW_PPQN &&
                      q->loop[1] == 12 * DAW_PPQN && q->looping,
                  "the loop brace, on");
  DAW_TEST_ASSERT(q && same_render(p, q), "and it renders the same bits");
  free(b);
  daw_project_free(q);
  /* the folder: the sampler's one file copied, named relative */
  int saved = daw_project_save(p, dir, err, sizeof err);
  char *c = saved ? text_of(p, dir) : NULL;
  DAW_TEST_ASSERT(c && strstr(c, "\"path\": \"samples/Kick.wav\""),
                  "the sampler's one file (a pad) copied into samples/ (%s)",
                  saved ? "" : err);
  q = daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(q && !warn[0] && same_render(p, q),
                  "loaded from the folder: the same bits");
  free(c);
  free(a);
  daw_project_free(q);
  daw_project_free(p);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

static void test_missing(void) {
  const char *text =
      "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
      " \"tracks\": [{\"id\": 1, \"name\": \"Piano\", \"kind\": \"midi\","
      " \"parent\": -1, \"chain\": {\"devices\": [{\"type\": "
      "\"daw.sampler\", \"id\": 1, \"keymap\": {\"source\": \"sfz\","
      " \"path\": \"libs/gone.sfz\", \"name\": \"Gone\"}}]}},"
      " {\"id\": 2, \"name\": \"Lane\", \"kind\": \"midi\", \"parent\": -1,"
      " \"chain\": {\"devices\": [{\"type\": \"utrk.voice\", \"id\": 2,"
      " \"sample\": \"samples/gone.wav\"}]}}]}";
  char warn[1024];
  DAW_PROJECT *p = parse(text, "/nonexistent", warn, sizeof warn);
  DAW_TEST_ASSERT(p && strstr(warn, "gone.sfz") && strstr(warn, "silent") &&
                      p->n_tracks == 2,
                  "a missing SFZ and a missing sample: loaded, each a warning");
  const DAW_KEYMAP *k = p ? p->tracks[0]->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(k && k->n_regions == 0 && k->source == DAW_KEYMAP_SFZ &&
                      !strcmp(k->path, "/nonexistent/libs/gone.sfz"),
                  "the sampler on an empty keymap that keeps its source");
  char *again = p ? text_of(p, "/nonexistent") : NULL;
  DAW_TEST_ASSERT(again && strstr(again, "\"path\": \"libs/gone.sfz\""),
                  "saved again, it still names it");
  free(again);
  daw_project_free(p);
}

/* audio clips whose file is gone stay in the project, silent, however it's
 * saved; one line for the file, not one a clip */
static void test_missing_clips(void) {
  const char *text =
      "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
      " \"tracks\": [{\"id\": 1, \"name\": \"Loop\", \"kind\": \"audio\","
      " \"parent\": -1, \"chain\": {\"devices\": []}, \"clips\": ["
      "{\"start\": 0, \"length\": 960, \"sample\": \"samples/gone.wav\","
      " \"offset\": 5, \"gain\": -3},"
      "{\"start\": 960, \"length\": 480, \"sample\": \"samples/gone.wav\","
      " \"offset\": 0, \"gain\": 0}]}]}";
  char warn[1024], err[512] = "", tmp[64], file[128], bak[128];
  DAW_PROJECT *p = parse(text, "/nonexistent", warn, sizeof warn);
  const DAW_TRACK *t = p && p->n_tracks ? p->tracks[0] : NULL;
  DAW_TEST_ASSERT(t && t->n_clips == 2 && t->clips[0]->sample &&
                      t->clips[0]->sample == t->clips[1]->sample &&
                      t->clips[0]->sample->missing,
                  "both clips kept on one stand-in");
  DAW_TEST_ASSERT(strstr(warn, "gone.wav"), "the file said in the warning");
  size_t lines = 0;
  for (const char *c = warn; *c; c++) {
    lines += *c == '\n';
  }
  DAW_TEST_ASSERT(lines == 1, "a line for the file (%zu)", lines);
  char *again = p ? text_of(p, "/nonexistent") : NULL;
  DAW_TEST_ASSERT(again && strstr(again, "\"sample\": \"samples/gone.wav\"") &&
                      strstr(again, "\"offset\": 5"),
                  "saved in its folder: named, its place kept");
  free(again);

  snprintf(tmp, sizeof tmp, "/tmp/daw-project-gone-%d", (int)getpid());
  DAW_TEST_ASSERT(p && daw_project_save(p, tmp, err, sizeof err),
                  "saved elsewhere: not stopped by it (%s)", err);
  snprintf(file, sizeof file, "%s/project.json", tmp);
  snprintf(bak, sizeof bak, "%s/project.json.bak", tmp);
  char *there = daw_file_text(file, 1 << 20, "", err, sizeof err);
  DAW_TEST_ASSERT(there && strstr(there, "/nonexistent/samples/gone.wav"),
                  "there it names the file where it was");
  struct stat st;
  DAW_TEST_ASSERT(stat(bak, &st) != 0, "no backup of nothing");
  DAW_TEST_ASSERT(p && daw_project_save(p, tmp, err, sizeof err) &&
                      stat(bak, &st) == 0,
                  "saved over itself: the last one kept");
  char *old = daw_file_text(bak, 1 << 20, "", err, sizeof err);
  DAW_TEST_ASSERT(old && there && !strcmp(old, there), "... whole");
  free(old);
  free(there);
  daw_project_free(p);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

/* a device's id from before it was renamed loads as the device it is */
static void test_old_id(void) {
  const char *text =
      "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
      " \"tracks\": [{\"id\": 1, \"name\": \"A\", \"kind\": \"audio\","
      " \"parent\": -1, \"chain\": {\"devices\": [{\"type\": "
      "\"daw.serumfx\", \"id\": 1}]}}]}";
  char warn[256];
  DAW_PROJECT *p = parse(text, NULL, warn, sizeof warn);
  const DAW_DEVICE *d = p ? p->tracks[0]->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(d && !strcmp(d->type->id, "daw.multifx"),
                  "daw.serumfx loads as daw.multifx");
  char *t = p ? text_of(p, NULL) : NULL;
  DAW_TEST_ASSERT(t && strstr(t, "daw.multifx") && !strstr(t, "daw.serumfx"),
                  "... and saves under its name");
  free(t);
  daw_project_free(p);
}

static void test_refused(void) {
  static const struct {
    const char *text, *why;
  } BAD[] = {
      {"{", "not a project"},
      {"{\"ctui-daw\": \"preset\", \"version\": 1}", "not a ctui-daw project"},
      {"{\"ctui-daw\": \"project\", \"version\": 9, \"rate\": 48000}", "newer"},
      {"{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 5}", "rate"},
      {"{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
       " \"tracks\": [{\"name\": \"a\"}, {\"name\": \"b\", \"parent\": 0}]}",
       "group"},
      {"{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
       " \"tempo\": [{\"tick\": 5, \"num\": \"1\", \"den\": \"1\"}]}",
       "tempo"},
      {"{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
       " \"tracks\": [{\"chain\": {\"devices\": [{\"type\": \"vst.x\"}]}}]}",
       "no such device"},
  };
  for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
    char err[256] = "", warn[64];
    DAW_PROJECT *p = daw_project_parse(BAD[i].text, NULL, 0, err, sizeof err,
                                       warn, sizeof warn);
    DAW_TEST_ASSERT(!p && strstr(err, BAD[i].why), "refused: %s", err);
    daw_project_free(p);
  }
  char dir[4096];
  DAW_TEST_ASSERT(
      !daw_project_is("data/utrk", dir, sizeof dir) &&
          !daw_project_is("data/utrk/fixture.utrk", dir, sizeof dir),
      "a folder without project.json isn't a project");
  char tmp[] = "/tmp/daw-folder-XXXXXX";
  if (mkdtemp(tmp)) {
    char f[64];
    snprintf(f, sizeof f, "%s/notes.txt", tmp);
    const int empty = !daw_folder_used(tmp);
    FILE *fp = fopen(f, "w");
    if (fp) {
      fclose(fp);
    }
    DAW_TEST_ASSERT(empty && daw_folder_used(tmp) &&
                        !daw_folder_used("/nonexistent-daw-folder"),
                    "a folder with files in it is used, an empty or absent "
                    "one isn't (a save-as asks first)");
    remove(f);
    rmdir(tmp);
  }
}

/* an audio track: its clip's sample converted into the cache, collected
 * into samples/ on save, loaded back from there -- the same text, the
 * same bits */
static void test_audio(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char cache[600], src[600], dir[600], err[256], warn[512] = "";
  snprintf(cache, sizeof cache, "%s/cache", tmp);
  setenv("XDG_CACHE_HOME", cache, 1);
  snprintf(src, sizeof src, "%s/take.wav", tmp);
  fx_wav(src, 44100, 44100, 330.0, 0.5, -1);
  snprintf(cache, sizeof cache, "%s/cache/ctui-daw/resampled", tmp);
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_SAMPLE *s = daw_clip_sample(p, src, cache, 0, err, sizeof err);
  DAW_TRACK *t = daw_track_add(p, "Vox", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *c =
      s ? daw_clip_add_audio(t, DAW_PPQN, DAW_PPQN * 2, s, 1234, RATE) : NULL;
  if (c) {
    c->gain = -4.5f;
    c->fade_out = 2000;
    c->curve_in = 0.4f;
    c->curve_out = -0.25f;
    c->warp = 1;
    c->bpm_milli = 98500;
    c->tonal = 1;
    c->transpose = -350;
    c->formants = 1;
    c->fx = DAW_CLIP_REVERSE | DAW_CLIP_MONO;
    daw_clip_marker_add(c, 480, 20000);
    daw_clip_marker_add(c, 1440, 50000);
  }
  daw_chain_add(&t->chain, "daw.eq8");
  p->length = DAW_PPQN * 4;
  snprintf(dir, sizeof dir, "%s/Song", tmp);
  int saved = c && daw_project_save(p, dir, err, sizeof err);
  char *a = saved ? text_of(p, dir) : NULL;
  DAW_TEST_ASSERT(saved && a && strstr(a, "\"kind\": \"audio\"") &&
                      strstr(a, "\"offset\": 1234, \"gain\": -4.5") &&
                      strstr(a, "\"curve_in\": 0.4, \"curve_out\": -0.25") &&
                      strstr(a, "\"tonal\": true, \"transpose\": -350, "
                                "\"formants\": true") &&
                      strstr(a, "\"warp\": true, \"bpm_milli\": 98500") &&
                      strstr(a, "\"markers\": [[480, 20000], [1440, 50000]]") &&
                      strstr(a, "\"sample\": \"samples/take-"),
                  "saved: an audio track, its clip, the converted copy "
                  "named in samples/ (%s)",
                  saved ? "" : err);
  DAW_PROJECT *q =
      saved ? daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn)
            : NULL;
  DAW_CLIP *qc = q && q->n_tracks ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(
      q && !warn[0] && q->tracks[0]->kind == DAW_TRACK_AUDIO && qc &&
          qc->sample && !strncmp(qc->sample->path, dir, strlen(dir)) &&
          qc->sample->total == s->total && qc->offset == 1234 && qc->warp &&
          qc->bpm_milli == 98500 && qc->fade_out == 2000 &&
          qc->curve_in == 0.4f && qc->curve_out == -0.25f && qc->tonal &&
          qc->transpose == -350 && qc->formants &&
          qc->fx == (DAW_CLIP_REVERSE | DAW_CLIP_MONO) && qc->sample->peaks &&
          qc->n_markers == 2 && qc->markers[1].tick == 1440 &&
          qc->markers[1].frame == 50000,
      "loaded: the clip's sample from the folder's copy, its "
      "length and waveform");
  char *b = q ? text_of(q, dir) : NULL;
  DAW_TEST_ASSERT(a && b && !strcmp(a, b) && same_render(p, q),
                  "the same text, the same bits");
  free(a);
  free(b);
  daw_project_free(q);
  daw_project_free(p);
  if (daw_test_rm_rf(tmp) != 0) {
    printf("    (can't remove %s)\n", tmp);
  }
}

/* an audio track's input, monitoring and arm (d4a) back as they were;
 * a file from before them: no input, Auto */
static void test_inputs(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "Vox", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *b = daw_track_add(p, "Gtr", DAW_TRACK_AUDIO, -1);
  daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  a->input.source = strdup("alsa_input.usb-Generic \"io2\"");
  a->input.channel = 1;
  a->input.channels = 1;
  a->monitor = DAW_MONITOR_IN;
  a->arm = 1;
  b->monitor = DAW_MONITOR_OFF;
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qa = q ? q->tracks[0] : NULL, *qb = q ? q->tracks[1] : NULL;
  DAW_TEST_ASSERT(
      qa && qa->input.source &&
          !strcmp(qa->input.source, "alsa_input.usb-Generic \"io2\"") &&
          qa->input.channel == 1 && qa->input.channels == 1 &&
          qa->monitor == DAW_MONITOR_IN && qa->arm,
      "a track's input (its second channel, mono), In, armed");
  DAW_TEST_ASSERT(qb && !qb->input.source && qb->input.channels == 2 &&
                      qb->monitor == DAW_MONITOR_OFF && !qb->arm &&
                      qb->slot[0] == -1,
                  "no input, Off, not armed; no slots from a file");
  DAW_TEST_ASSERT(text && !strstr(strstr(text, "\"Keys\""), "monitor"),
                  "a MIDI track on Auto says nothing of them");
  /* an older file: b's lines about them cut out */
  char *cut =
      text ? strstr(text, "\"input\": null, \"monitor\": \"off\",") : NULL;
  if (cut) {
    memmove(cut, cut + 32, strlen(cut + 32) + 1);
  }
  DAW_PROJECT *old = cut ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  if (old) {
    daw_track_free(daw_track_detach(old, 0));
  }
  DAW_TEST_ASSERT(old && !strcmp(old->tracks[0]->name, "Gtr") &&
                      !old->tracks[0]->input.source &&
                      old->tracks[0]->monitor == DAW_MONITOR_AUTO &&
                      !old->tracks[0]->arm,
                  "an older file: no input, Auto, not armed (%s)", warn);
  free(text);
  daw_project_free(p);
  daw_project_free(q);
  daw_project_free(old);
}

/* m3: a MIDI track's input, monitoring and arm; a default one says
 * nothing */
static void test_midi_in(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *c = daw_track_add(p, "Pads", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "Plain", DAW_TRACK_MIDI, -1);
  a->midi_in = strdup("TD-3:TD-3 MIDI 1");
  a->midi_channel = 2;
  a->monitor = DAW_MONITOR_IN;
  a->arm = 1;
  b->midi_in = strdup(DAW_MIDI_IN_KEYS);
  b->monitor = DAW_MONITOR_OFF;
  c->midi_channel = 16;
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *const *t = q ? (const DAW_TRACK *const *)q->tracks : NULL;
  DAW_TEST_ASSERT(t && t[0]->midi_in &&
                      !strcmp(t[0]->midi_in, "TD-3:TD-3 MIDI 1") &&
                      t[0]->midi_channel == 2 &&
                      t[0]->monitor == DAW_MONITOR_IN && t[0]->arm,
                  "a port and a channel, In, armed");
  DAW_TEST_ASSERT(t && t[1]->midi_in &&
                      !strcmp(t[1]->midi_in, DAW_MIDI_IN_KEYS) &&
                      !t[1]->midi_channel && t[1]->monitor == DAW_MONITOR_OFF &&
                      !t[1]->arm && !t[2]->midi_in && t[2]->midi_channel == 16,
                  "the keyboard alone, Off; every port's channel 16");
  DAW_TEST_ASSERT(t && !t[3]->midi_in && !t[3]->midi_channel &&
                      t[3]->monitor == DAW_MONITOR_AUTO && text &&
                      !strstr(strstr(text, "\"Plain\""), "midi_in") &&
                      !strstr(strstr(text, "\"Plain\""), "monitor"),
                  "every port's every channel, Auto: nothing said");
  char *again = q ? text_of(q, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  free(text);
  free(again);
  daw_project_free(p);
  daw_project_free(q);
}

/* take lanes (d4d): saved with their names and clips, shown or not */
static void test_takes(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *k = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *l = daw_take_add(k, "Take 1");
  daw_clip_note(daw_clip_add(l, 0, 960), 0, 480, 60, 0.5f);
  daw_take_add(k, "Take 4");
  k->takes_shown = 1;
  daw_track_add(p, "Plain", DAW_TRACK_MIDI, -1);
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qk = q ? q->tracks[0] : NULL;
  DAW_TEST_ASSERT(
      qk && qk->n_takes == 2 && qk->takes_shown &&
          !strcmp(qk->takes[0]->name, "Take 1") &&
          !strcmp(qk->takes[1]->name, "Take 4") && qk->takes[0]->n_clips == 1 &&
          qk->takes[0]->clips[0]->n_notes == 1 &&
          qk->takes[0]->kind == DAW_TRACK_MIDI && !qk->takes[1]->n_clips,
      "the lanes back, their clips and notes, shown");
  char *again = q ? text_of(q, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  DAW_TEST_ASSERT(text && !strstr(strstr(text, "\"Plain\""), "takes"),
                  "a track with none says nothing of them");
  free(text);
  free(again);
  daw_project_free(p);
  daw_project_free(q);
}

/* d5b: return tracks, sends, pre, a drum rack's returns */
/* a return into a group: its group by the file's id, back by the new */
static void test_return_into(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *g = daw_track_add(p, "Pre", DAW_TRACK_GROUP, -1);
  daw_track_add(p, "Keys", DAW_TRACK_MIDI, 0);
  DAW_TRACK *a = daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(p, "Delay", DAW_TRACK_RETURN, -1);
  a->into = g->id;
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  DAW_TEST_ASSERT(q && q->n_tracks == 4 &&
                      q->tracks[2]->into == q->tracks[0]->id &&
                      !q->tracks[3]->into && daw_track_up(q, 2) == 0,
                  "Verb into Pre, Delay into the master");
  char *again = q ? text_of(q, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  free(text);
  free(again);
  daw_project_free(q);
  daw_project_free(p);
}

static void test_returns(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *k = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *drum = daw_chain_add(&k->chain, DAW_DRUM_RACK);
  DAW_CHAIN *pad = daw_rack_add_chain(drum, "Kick");
  DAW_CHAIN *room = daw_rack_add_return(drum, "Room");
  daw_chain_add(room, "udsp.clip");
  pad->mixer.send[0] = 0.25f;
  room->pre = 1;
  DAW_TRACK *a = daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(p, "Delay", DAW_TRACK_RETURN, -1);
  a->chain.pre = 1;
  a->chain.mixer.send[1] = 0.5f;
  k->chain.mixer.send[1] = 0.125f;
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qk = q ? q->tracks[0] : NULL;
  const DAW_DEVICE *qd =
      qk && qk->chain.n_devices ? qk->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(
      q && q->n_tracks == 3 && q->tracks[1]->kind == DAW_TRACK_RETURN &&
          q->tracks[1]->chain.pre && !q->tracks[2]->chain.pre &&
          q->tracks[1]->chain.mixer.send[1] == 0.5f && qk &&
          qk->chain.mixer.send[0] == 0.0f && qk->chain.mixer.send[1] == 0.125f,
      "the returns back, pre, the sends");
  DAW_TEST_ASSERT(qd && qd->n_returns == 1 &&
                      !strcmp(qd->returns[0]->name, "Room") &&
                      qd->returns[0]->pre && qd->returns[0]->n_devices == 1 &&
                      qd->chains[0]->mixer.send[0] == 0.25f,
                  "the drum rack's return, its device, the pad's send");
  char *again = q ? text_of(q, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  DAW_TEST_ASSERT(text && !strstr(strstr(text, "\"Delay\""), "\"sends\"") &&
                      !strstr(strstr(text, "\"Delay\""), "\"pre\""),
                  "a chain with none says nothing of them");
  free(text);
  free(again);
  daw_project_free(p);
  daw_project_free(q);
}

/* d5c: a device's lane and the mixer's, a curve, off, shown; an empty
 * one and one on a device gone left out */
static void test_automation(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *g = daw_chain_add(&t->chain, "utrk.gain");
  DAW_ENVELOPE *lv = daw_env_get(t, DAW_AUTO_DEVICE, g->id, 1);
  daw_env_insert(lv, 0, 0.25f);
  daw_env_insert(lv, 960, 0.75f);
  lv->points[0].curve = -0.5f;
  daw_env_insert(lv, 1920, 0.5f);
  lv->points[1].shape = DAW_AUTO_STAIRS; /* tension 0: written */
  lv->shown = 1;
  DAW_ENVELOPE *sd = daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + 2);
  daw_env_insert(sd, 480, 0.5f);
  sd->off = 1;
  daw_env_get(t, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN); /* empty */
  DAW_ENVELOPE *gone = daw_env_get(t, DAW_AUTO_DEVICE, 99999, 0);
  daw_env_insert(gone, 0, 0.5f);
  char warn[256] = "";
  char *text = text_of(p, "/tmp");
  DAW_PROJECT *q = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qt = q ? q->tracks[0] : NULL;
  const DAW_DEVICE *qg = qt ? qt->chain.devices[0] : NULL;
  const DAW_ENVELOPE *ql =
      qg ? daw_env_find(qt, DAW_AUTO_DEVICE, qg->id, 1) : NULL;
  const DAW_ENVELOPE *qs =
      qt ? daw_env_find(qt, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + 2) : NULL;
  DAW_TEST_ASSERT(qt && qt->n_envs == 2 && ql && ql->n_points == 3 &&
                      ql->points[1].tick == 960 &&
                      ql->points[1].value == 0.75f &&
                      ql->points[0].curve == -0.5f &&
                      ql->points[0].shape == DAW_AUTO_CURVE &&
                      ql->points[1].shape == DAW_AUTO_STAIRS &&
                      ql->points[1].curve == 0.0f && ql->shown && !ql->off &&
                      qs && qs->off && qs->n_points == 1,
                  "the gain's pan lane (its curve, its stairs, shown) and send "
                  "C's (off) back; the empty one and the gone device's not");
  DAW_TEST_ASSERT(text && strstr(text, "[960, 0.75, 0, \"stairs\"]") &&
                      strstr(text, "[1920, 0.5]"),
                  "a shape written after its tension, none on the last");
  char *again = q ? text_of(q, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  /* a later version's shape: read as a curve, its tension kept */
  char *later = text ? strdup(text) : NULL;
  char *at = later ? strstr(later, "\"stairs\"") : NULL;
  if (at) {
    memcpy(at, "\"spline\"", 8);
  }
  DAW_PROJECT *r = at ? parse(later, "/tmp", warn, sizeof warn) : NULL;
  const DAW_ENVELOPE *rl =
      r ? daw_env_find(r->tracks[0], DAW_AUTO_DEVICE,
                       r->tracks[0]->chain.devices[0]->id, 1)
        : NULL;
  DAW_TEST_ASSERT(rl && rl->n_points == 3 &&
                      rl->points[1].shape == DAW_AUTO_CURVE,
                  "an unknown shape: a curve");
  daw_project_free(r);
  free(later);
  free(text);
  free(again);
  daw_project_free(p);
  daw_project_free(q);
}

/* the song's key and the views' grids (refinements round 2): saved only
 * when set, read back; a bad one left as new */
static void test_view(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char *plain = text_of(p, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"key\"") && !strstr(plain, "grids"),
                  "a new project's text has neither");
  p->key_root = 9;
  p->key_scale = daw_scale_find("Dorian");
  p->key_lock = 1;
  p->grid_roll = (DAW_GRIDSET){-2, 2, 1, 0};
  char *t = text_of(p, NULL);
  DAW_PROJECT *q = t ? parse(t, NULL, NULL, 0) : NULL;
  DAW_TEST_ASSERT(
      q && q->key_root == 9 && q->key_scale == p->key_scale && q->key_lock &&
          q->grid_roll.fixed == -2 && q->grid_roll.triplet &&
          !q->grid_roll.snap && q->grid_arrange.width == 2 &&
          q->grid_arrange.snap,
      "A Dorian, locked; the roll's grid fixed at 2 bars, triplets, "
      "no snap");
  char *t2 = q ? text_of(q, NULL) : NULL;
  DAW_TEST_ASSERT(t2 && !strcmp(t, t2), "the same text back");
  daw_project_free(q);
  /* a grid that isn't one, a scale nobody knows: as new */
  char *bad = t ? malloc(strlen(t) + 16) : NULL;
  if (bad) {
    strcpy(bad, t);
    char *f = strstr(bad, "\"fixed\": -2");
    char *k = strstr(bad, "Dorian");
    if (f && k) {
      memcpy(f, "\"fixed\": -3", 11);
      memcpy(k, "Dorkan", 6);
    }
    q = parse(bad, NULL, NULL, 0);
    DAW_TEST_ASSERT(q && q->grid_roll.fixed == 0 && q->key_scale == 0,
                    "-3 bars: adaptive; an unknown scale: none");
    daw_project_free(q);
  }
  free(bad);
  free(t);
  free(t2);
  free(plain);
  daw_project_free(p);
}

/* the song's info: "info" only when a field's set, each field back as
 * it was (a comment's lines, quotes, UTF-8), blanks trimmed, empty unset,
 * an unknown key and a value that isn't text left */
static void test_info(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char *plain = text_of(p, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"info\""),
                  "a new project's text has no info");
  daw_project_set_info(p, DAW_INFO_TITLE, "  Nacht \"Bus\"  ");
  daw_project_set_info(p, DAW_INFO_ARTIST, "Ünïcödé ✓");
  daw_project_set_info(p, DAW_INFO_COMMENT, "two\nlines\n");
  daw_project_set_info(p, DAW_INFO_GENRE, " \t ");
  daw_project_set_info(p, DAW_INFO_URL, "https://example.org");
  DAW_TEST_ASSERT(!strcmp(p->info[DAW_INFO_TITLE], "Nacht \"Bus\"") &&
                      !strcmp(p->info[DAW_INFO_COMMENT], "two\nlines") &&
                      !p->info[DAW_INFO_GENRE],
                  "trimmed; only blanks: unset");
  char *t = text_of(p, NULL);
  DAW_PROJECT *q = t ? parse(t, NULL, NULL, 0) : NULL;
  int same = q != NULL;
  for (int i = 0; q && i < DAW_INFO_FIELDS; i++) {
    same &= p->info[i] ? q->info[i] && !strcmp(p->info[i], q->info[i])
                       : !q->info[i];
  }
  DAW_TEST_ASSERT(same, "every field back as it was");
  char *t2 = q ? text_of(q, NULL) : NULL;
  DAW_TEST_ASSERT(t2 && !strcmp(t, t2), "the same text back");
  daw_project_free(q);
  char *bad = t ? malloc(strlen(t) + 64) : NULL;
  char *at = bad ? (strcpy(bad, t), strstr(bad, "\"info\": {")) : NULL;
  if (at) {
    at += strlen("\"info\": {");
    const char *ins = "\"mood\": \"x\", \"year\": 2026, ";
    memmove(at + strlen(ins), at, strlen(at) + 1);
    memcpy(at, ins, strlen(ins));
    q = parse(bad, NULL, NULL, 0);
    DAW_TEST_ASSERT(q && !q->info[DAW_INFO_YEAR] &&
                        !strcmp(q->info[DAW_INFO_URL], "https://example.org"),
                    "an unknown key and a number for the year: left");
    daw_project_free(q);
  }
  DAW_TEST_ASSERT(!strcmp(daw_info_key(DAW_INFO_COPYRIGHT), "copyright") &&
                      !daw_info_key(DAW_INFO_FIELDS),
                  "the keys");
  free(bad);
  free(t);
  free(t2);
  free(plain);
  daw_project_free(p);
}

/* a track's colour (session 97): "color": "#rrggbb" only when it has
 * one; a group's shown by its tracks without; text that isn't one none */
/* a clip's own name and colour: written only when set, kept by a split */
static void test_clip_looks(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 4 * DAW_PPQN) : NULL;
  DAW_HISTORY *h = p ? daw_history_new(p, 8) : NULL;
  if (!c || !h) {
    DAW_TEST_ASSERT(0, "the clip made");
    daw_history_free(h);
    daw_project_free(p);
    return;
  }
  char *plain = text_of(p, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"color\"") &&
                      !strstr(plain, "\"name\": \"Hook\""),
                  "none: not written");
  free(plain);
  snprintf(c->name, sizeof c->name, "Hook \"A\"");
  c->color = 0x4fb8a8u | DAW_COLOR_SET;
  char err[256], warn[256] = "";
  char *text = text_of(p, NULL);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  const DAW_CLIP *r =
      q && q->n_tracks && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(r && !strcmp(r->name, c->name) && r->color == c->color,
                  "read back");
  free(text);
  daw_project_free(q);
  daw_edit_begin(h, "Split", 0);
  DAW_CLIP *half = daw_arr_split(h, p, t, c, 2 * DAW_PPQN);
  daw_edit_end(h);
  DAW_TEST_ASSERT(half && t->n_clips == 2 &&
                      !strcmp(t->clips[1]->name, t->clips[0]->name) &&
                      t->clips[1]->color == t->clips[0]->color,
                  "a split's two halves keep them");
  daw_history_free(h);
  daw_project_free(p);
}

static void test_colors(void) {
  DAW_TEST_ASSERT(
      daw_color_parse("#E08a4F") == (0xe08a4fu | DAW_COLOR_SET) &&
          daw_color_parse("102030") == (0x102030u | DAW_COLOR_SET) &&
          !daw_color_parse("#12345") && !daw_color_parse("#1234567") &&
          !daw_color_parse("#12345g") && !daw_color_parse(NULL),
      "parsed: #rrggbb, the # optional; else none");
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *g = daw_track_add(p, "Group", DAW_TRACK_GROUP, -1);
  DAW_TRACK *in = daw_track_add(p, "In", DAW_TRACK_MIDI, 0);
  DAW_TRACK *own = daw_track_add(p, "Own", DAW_TRACK_MIDI, 0);
  DAW_TRACK *out = daw_track_add(p, "Out", DAW_TRACK_MIDI, -1);
  if (!g || !in || !own || !out) {
    DAW_TEST_ASSERT(0, "the tracks made");
    daw_project_free(p);
    return;
  }
  char *plain = text_of(p, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"color\""), "none: not written");
  g->color = 0x804020u | DAW_COLOR_SET;
  own->color = 0x00ff7fu | DAW_COLOR_SET;
  DAW_TEST_ASSERT(daw_track_color(p, 1) == g->color &&
                      daw_track_color(p, 2) == own->color &&
                      !daw_track_color(p, 3),
                  "shown: its own, else its group's, else none");
  own->lane_rows = 9;
  p->lane_zoom = 1;
  p->wave_log = 1;
  p->wave_zoom = 8.0f;
  char *t = text_of(p, NULL);
  DAW_PROJECT *q = t ? parse(t, NULL, NULL, 0) : NULL;
  DAW_TEST_ASSERT(q && q->tracks[2]->lane_rows == 9 &&
                      !q->tracks[0]->lane_rows && q->lane_zoom && q->wave_log &&
                      q->wave_zoom == 8.0f,
                  "a track's height and Auto Zoom saved and loaded back");
  DAW_TEST_ASSERT(t && strstr(t, "\"color\": \"#804020\"") && q &&
                      q->n_tracks == 4 && q->tracks[0]->color == g->color &&
                      !q->tracks[1]->color &&
                      q->tracks[2]->color == own->color && !q->tracks[3]->color,
                  "saved and loaded back");
  daw_project_free(q);
  free(t);
  free(plain);
  daw_project_free(p);
}

/* a muted clip (session 91): "muted": true, only when it is */
static void test_muted(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "Synth", DAW_TRACK_MIDI, -1);
  daw_clip_add(t, 0, 960);
  DAW_CLIP *c = daw_clip_add(t, 960, 960);
  daw_clip_note(c, 0, 240, 60, 0.8f);
  char *plain = text_of(p, NULL);
  c->muted = 1;
  char *t1 = text_of(p, NULL);
  DAW_PROJECT *q = t1 ? parse(t1, NULL, NULL, 0) : NULL;
  DAW_TEST_ASSERT(plain && !strstr(plain, "muted") && t1 &&
                      strstr(t1, "\"muted\": true"),
                  "written only for a muted clip");
  DAW_TEST_ASSERT(q && q->n_tracks == 1 && q->tracks[0]->n_clips == 2 &&
                      !q->tracks[0]->clips[0]->muted &&
                      q->tracks[0]->clips[1]->muted &&
                      q->tracks[0]->clips[1]->n_notes == 1,
                  "read back: muted, its notes kept");
  char *t2 = q ? text_of(q, NULL) : NULL;
  DAW_TEST_ASSERT(t2 && !strcmp(t1, t2), "the same text back");
  free(plain);
  free(t1);
  free(t2);
  daw_project_free(q);
  daw_project_free(p);
}

/* the library's l1: another project's tracks and devices read into this
 * one -- a group with its tracks, sends by the returns' names, a return
 * brought along, sidechains kept only with their source, automation of
 * a send following it; a bad index adds nothing */
/* a track preset: the sound, sends by name, a group's tracks with it */
static void test_track_preset(void) {
  char err[256], warn[1024];
  DAW_PROJECT *src = daw_project_new(RATE);
  DAW_TRACK *grp = daw_track_add(src, "Drums", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(src, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(src, "Bass", DAW_TRACK_MIDI, -1);
  daw_track_add(src, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(src, "Echo", DAW_TRACK_RETURN, -1);
  grp->color = DAW_COLOR_SET | 0x123456u;
  kick->arm = 1;
  kick->chain.mixer.send[0] = 0.5f;
  kick->chain.mixer.send[1] = 0.25f;
  kick->chain.mixer.volume = 0.75f;
  daw_device_set(daw_chain_add(&kick->chain, "daw.synth"), "cutoff", 812.25f);
  daw_clip_note(daw_clip_add(kick, 0, 960), 0, 240, 36, 1.0f);
  daw_env_insert(daw_env_get(kick, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME), 0,
                 0.5f);
  DAW_DEVICE *comp = daw_chain_add(&kick->chain, "daw.compressor");
  daw_device_route(comp, 1, bass, DAW_TAP_POST_FX); /* not in the preset */
  const size_t which[] = {0};
  char *text = daw_track_preset_text(src, which, 1, err, sizeof err);
  DAW_TEST_ASSERT(text != NULL, "the text written (%s)", text ? "" : err);
  if (!text) {
    daw_project_free(src);
    return;
  }
  DAW_TEST_ASSERT(daw_track_preset_is(text), "it reads as a track preset");
  DAW_TEST_ASSERT(!strstr(text, "\"clips\"") && !strstr(text, "automation") &&
                      !strstr(text, "\"arm\"") && !strstr(text, "inputs"),
                  "no clips, automation, arm or sidechains in it");
  DAW_TEST_ASSERT(!daw_track_preset_is("{\"ctui-daw\": \"preset\"}"),
                  "a device's preset isn't one");

  /* its returns the other way round, no Echo; a track there before */
  DAW_PROJECT *p = daw_project_new(RATE);
  daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  DAW_TRACK **added = NULL;
  int n = daw_track_preset_load(p, text, 0, &added, err, sizeof err, warn,
                                sizeof warn);
  DAW_TEST_ASSERT(n == 2, "the group and its track (%d, %s)", n,
                  n < 0 ? err : "");
  if (n == 2) {
    const DAW_TRACK *g = added[0], *k = added[1];
    DAW_TEST_ASSERT(!strcmp(g->name, "Drums") && g->color == grp->color,
                    "the group, its colour");
    DAW_TEST_ASSERT(k->parent == daw_track_index(p, g), "its track in it");
    DAW_TEST_ASSERT(k->chain.mixer.send[0] == 0.5f &&
                        k->chain.mixer.send[1] == 0.0f,
                    "the send by the return's name");
    DAW_TEST_ASSERT(k->chain.mixer.volume == 0.75f, "the mixer");
    DAW_TEST_ASSERT(k->chain.n_devices == 2 &&
                        k->chain.devices[0]->params[daw_param_index(
                            k->chain.devices[0]->type, "cutoff")] == 812.25f,
                    "the chain");
    DAW_TEST_ASSERT(!k->n_clips && !k->arm, "no clips, not armed");
    DAW_TEST_ASSERT(strstr(warn, "Echo") != NULL, "the lost send said (%s)",
                    warn);
  }
  free(added);
  DAW_TEST_ASSERT(daw_track_preset_load(p, "{}", 0, &added, err, sizeof err,
                                        warn, sizeof warn) == -1 &&
                      !added,
                  "what isn't one refused");
  free(text);

  /* a whole group's sidechain inside the preset is kept */
  daw_device_route(comp, 1, kick, DAW_TAP_POST_FX);
  text = daw_track_preset_text(src, which, 1, err, sizeof err);
  DAW_TEST_ASSERT(text && strstr(text, "inputs"),
                  "a sidechain of its own kept");
  free(text);
  daw_project_free(p);
  daw_project_free(src);
}

/* a track preset's devices into a track there already: its effects
 * alone after the one given, the whole chain onto a MIDI track without
 * an instrument; nothing of a bad one */
static void test_track_preset_chain(void) {
  char err[256], warn[1024];
  DAW_PROJECT *src = daw_project_new(RATE);
  DAW_TRACK *lead = daw_track_add(src, "Lead", DAW_TRACK_MIDI, -1);
  daw_chain_add(&lead->chain, "daw.arpeggiator");
  daw_chain_add(&lead->chain, "daw.synth");
  daw_device_set(daw_chain_add(&lead->chain, "daw.compressor"), "ratio", 6.0f);
  daw_chain_add(&lead->chain, "daw.reverb");
  const size_t which[] = {0};
  char *text = daw_track_preset_text(src, which, 1, err, sizeof err);
  DAW_TEST_ASSERT(text != NULL, "the text written (%s)", text ? "" : err);
  if (!text) {
    daw_project_free(src);
    return;
  }
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *ret = daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  daw_chain_add(&ret->chain, "daw.utility");
  daw_chain_add(&ret->chain, "daw.saturator");
  const size_t tracks = p->n_tracks;
  int n = daw_track_preset_chain(p, text, 0, &ret->chain, 1, 0, err, sizeof err,
                                 warn, sizeof warn);
  DAW_TEST_ASSERT(n == 2 && ret->chain.n_devices == 4,
                  "its two effects into the return (%d, %s)", n,
                  n < 0 ? err : "");
  if (n == 2) {
    const DAW_DEVICE *c = ret->chain.devices[1];
    DAW_TEST_ASSERT(
        !strcmp(c->type->id, "daw.compressor") &&
            c->params[daw_param_index(c->type, "ratio")] == 6.0f &&
            !strcmp(ret->chain.devices[2]->type->id, "daw.reverb") &&
            !strcmp(ret->chain.devices[3]->type->id, "daw.saturator"),
        "after the one given, in order, its values");
  }
  DAW_TEST_ASSERT(strstr(warn, "2 devices left out") != NULL,
                  "what plays notes said (%s)", warn);
  DAW_TEST_ASSERT(p->n_tracks == tracks, "no track added");

  DAW_TRACK *keys = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  n = daw_track_preset_chain(p, text, 0, &keys->chain, 0, 1, err, sizeof err,
                             warn, sizeof warn);
  DAW_TEST_ASSERT(n == 4 && keys->chain.n_devices == 4 &&
                      !strcmp(keys->chain.devices[1]->type->id, "daw.synth") &&
                      !warn[0],
                  "the whole chain onto a MIDI track (%d, %s)", n, warn);

  const size_t before = ret->chain.n_devices;
  DAW_TEST_ASSERT(daw_track_preset_chain(p, "{\"ctui-daw\": \"preset\"}", 0,
                                         &ret->chain, 0, 0, err, sizeof err,
                                         warn, sizeof warn) == -1 &&
                      ret->chain.n_devices == before,
                  "a device's preset refused, nothing added");
  free(text);
  daw_project_free(p);
  daw_project_free(src);
}

/* the library: three projects, one rack of two effects in each and a
 * track; a frequency keyed to each song, the next an octave below it */
static void library_song(const char *root, const char *name, float hz,
                         float amount) {
  char dir[512], err[256];
  snprintf(dir, sizeof dir, "%s/%s", root, name);
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "Insert 3", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "BASS", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "daw.saturator");
  daw_chain_add(&b->chain, "daw.utility");
  DAW_DEVICE *d1 = daw_chain_add(&b->chain, "daw.disperser");
  DAW_DEVICE *d2 = daw_chain_add(&b->chain, "daw.disperser");
  daw_device_set(d1, "frequency", hz);
  daw_device_set(d2, "frequency", hz / 2.0f);
  daw_device_set(daw_chain_add(&b->chain, "daw.reverb"), "dry/wet", amount);
  daw_project_save(p, dir, err, sizeof err);
  daw_project_free(p);
}

static void test_library(void) {
  char tmp[] = "/tmp/daw-library-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char cache[512], presets[512], err[256], warn[1024], path[1024];
  snprintf(cache, sizeof cache, "%s/cache/library.json", tmp);
  snprintf(presets, sizeof presets, "%s/presets", tmp);
  char root[512];
  snprintf(root, sizeof root, "%s/songs", tmp);
  /* a little off a note, as set by ear */
  library_song(root, "A", 1244.5f, 40.0f);
  library_song(root, "B", 1250.0f, 40.0f);
  library_song(root, "C", 1480.0f, 40.0f);
  library_song(root, "D", 1760.0f, 40.0f);
  DAW_LIBRARY *l = daw_library_scan(root, cache, err, sizeof err);
  DAW_TEST_ASSERT(l != NULL, "scanned (%s)", l ? "" : err);
  if (!l) {
    return;
  }
  DAW_TEST_ASSERT(l->projects == 4 && l->read == 4, "all read");
  daw_library_free(l);
  l = daw_library_scan(root, cache, err, sizeof err);
  DAW_TEST_ASSERT(l && l->read == 0, "again: from the cache");
  const DAW_LIB_CANDIDATE *track = NULL, *run = NULL;
  for (size_t i = 0; l && i < l->n; i++) {
    const DAW_LIB_CANDIDATE *c = &l->c[i];
    track = c->kind == DAW_LIB_TRACK ? c : track;
    run = c->kind == DAW_LIB_RUN && c->devices == 2 ? c : run;
  }
  DAW_TEST_ASSERT(track && !strcmp(track->name, "BASS"),
                  "the track by its name (%s)", track ? track->name : "");
  DAW_TEST_ASSERT(track && track->n_projects == 4 && track->n_variants == 4,
                  "in four projects, each its own");
  if (!track) {
    daw_library_free(l);
    return;
  }
  DAW_LIB_VARY v;
  const int vary = daw_library_vary(track, &v, err, sizeof err);
  DAW_TEST_ASSERT(vary, "what varies (%s)", vary ? "" : err);
  DAW_TEST_ASSERT(vary && v.varying == 2 && v.n == 1,
                  "two parameters, one macro (%zu, %zu)", v.varying, v.n);
  if (vary && v.n == 1) {
    const DAW_LIB_MACRO *m = &v.m[0];
    DAW_TEST_ASSERT(!strcmp(m->name, "Key") && m->pitch && m->n_targets == 2,
                    "a key, two targets (%s)", m->name);
    DAW_TEST_ASSERT(fabsf(m->targets[0].max / m->targets[1].max - 2.0f) < 1e-3f,
                    "the octave kept");
    DAW_TEST_ASSERT(m->semitones >= 12, "every key reachable");
    DAW_TEST_ASSERT(fabsf(m->targets[0].value - 1244.51f) < 0.1f,
                    "the common value, on a note (%f)",
                    (double)m->targets[0].value);
    const int saved =
        daw_library_save(track, &v, presets, "Bass", path, sizeof path, err,
                         sizeof err, warn, sizeof warn);
    DAW_TEST_ASSERT(saved, "saved (%s)", saved ? "" : err);
    char *text = saved ? daw_preset_read(path, err, sizeof err) : NULL;
    DAW_PROJECT *p = daw_project_new(RATE);
    DAW_TRACK **added = NULL;
    const int n = text ? daw_track_preset_load(p, text, 0, &added, err,
                                               sizeof err, warn, sizeof warn)
                       : -1;
    DAW_TEST_ASSERT(n == 1, "the preset loads (%d)", n);
    if (n == 1) {
      const DAW_CHAIN *c = &added[0]->chain;
      DAW_TEST_ASSERT(c->n_devices == 3, "the two in one rack (%zu)",
                      c->n_devices);
      const DAW_DEVICE *rack = c->devices[1];
      DAW_TEST_ASSERT(rack->n_chains == 1 && rack->chains[0]->n_devices == 2 &&
                          rack->n_maps == 2 && (rack->macro_notes & 1) &&
                          !strcmp(rack->macro_name[0], "Key"),
                      "a rack with a named macro of notes");
    }
    free(added);
    free(text);
    daw_project_free(p);
  }
  if (vary) {
    daw_library_vary_free(&v);
  }
  /* the dispersers alone, a run: a rack of them */
  DAW_LIB_VARY rv;
  if (run && daw_library_vary(run, &rv, err, sizeof err)) {
    const int ok = daw_library_save(run, &rv, presets, "Run", path, sizeof path,
                                    err, sizeof err, warn, sizeof warn);
    DAW_TEST_ASSERT(ok, "a run saved (%s)", ok ? "" : err);
    char *text = ok ? daw_preset_read(path, err, sizeof err) : NULL;
    DAW_PROJECT *p = daw_project_new(RATE);
    DAW_TRACK *tr = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *d =
        text ? daw_preset_build(p, &tr->chain, 0, text, 0, err, sizeof err)
             : NULL;
    DAW_TEST_ASSERT(d && d->n_chains == 1 && d->chains[0]->n_devices == 2,
                    "it builds as a rack of two");
    free(text);
    daw_project_free(p);
    daw_library_vary_free(&rv);
  }
  DAW_TEST_ASSERT(run != NULL, "the run found");
  daw_library_free(l);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "cleaned up");
}

static void test_import(void) {
  char tmp[] = "/tmp/daw-import-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char dir[512], err[256], warn[1024];
  snprintf(dir, sizeof dir, "%s/Source", tmp);
  /* the source: Drums (a group) > Kick; Bass, sidechained from Kick,
   * sending into Verb; the returns Verb and Delay */
  DAW_PROJECT *src = daw_project_new(RATE);
  DAW_TRACK *grp = daw_track_add(src, "Drums", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(src, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(src, "Bass", DAW_TRACK_MIDI, -1);
  DAW_TRACK *verb = daw_track_add(src, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(src, "Delay", DAW_TRACK_RETURN, -1);
  daw_chain_add(&grp->chain, "daw.saturator");
  daw_clip_note(daw_clip_add(kick, 0, 960), 0, 240, 36, 1.0f);
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *syn = daw_chain_add(daw_rack_add_chain(rack, "saw"), "daw.synth");
  daw_device_set(syn, "cutoff", 812.25f);
  DAW_DEVICE *comp = daw_chain_add(&bass->chain, "daw.compressor");
  daw_device_route(comp, 1, kick, DAW_TAP_POST_MIXER);
  bass->chain.mixer.send[0] = 0.5f;
  bass->chain.mixer.send[1] = 0.25f;
  daw_env_insert(daw_env_get(bass, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + 0), 0,
                 0.75f);
  daw_chain_add(&verb->chain, "daw.reverb");
  const int saved = daw_project_save(src, dir, err, sizeof err);
  DAW_TEST_ASSERT(saved, "the source saved (%s)", saved ? "" : err);

  /* this one: its own Keys, the returns Delay and Verb the other way
   * round */
  DAW_PROJECT *p = daw_project_new(RATE);
  daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  daw_track_add(p, "Delay", DAW_TRACK_RETURN, -1);
  daw_track_add(p, "Verb", DAW_TRACK_RETURN, -1);
  DAW_TRACK **added = NULL;
  const size_t drums[] = {0};
  int n = daw_project_import(p, dir, drums, 1, 0, &added, err, sizeof err, warn,
                             sizeof warn);
  DAW_TEST_ASSERT(
      n == 2 && p->n_tracks == 5 && added[0] == p->tracks[1] &&
          added[1] == p->tracks[2] && !strcmp(p->tracks[1]->name, "Drums") &&
          p->tracks[1]->kind == DAW_TRACK_GROUP &&
          p->tracks[1]->chain.n_devices == 1 &&
          !strcmp(p->tracks[2]->name, "Kick") && p->tracks[2]->parent == 1 &&
          p->tracks[2]->n_clips == 1 && p->tracks[2]->clips[0]->n_notes == 1 &&
          p->tracks[2]->id != kick->id,
      "a group brings its track, after this one's, before the returns (%s)",
      n < 0 ? err : warn);
  free(added);

  /* Bass alone: its sends follow the names (Verb is this one's second),
   * its sidechain's source didn't come */
  const size_t only_bass[] = {2};
  n = daw_project_import(p, dir, only_bass, 1, 0, &added, err, sizeof err, warn,
                         sizeof warn);
  const DAW_TRACK *b = n == 1 ? added[0] : NULL;
  const DAW_DEVICE *bc =
      b && b->chain.n_devices == 2 ? b->chain.devices[1] : NULL;
  const DAW_DEVICE *bs = b && b->chain.n_devices == 2 &&
                                 b->chain.devices[0]->n_chains == 1 &&
                                 b->chain.devices[0]->chains[0]->n_devices == 1
                             ? b->chain.devices[0]->chains[0]->devices[0]
                             : NULL;
  DAW_TEST_ASSERT(
      b && p->tracks[3] == b && b->chain.mixer.send[0] == 0.25f &&
          b->chain.mixer.send[1] == 0.5f && bs &&
          bs->params[daw_param_index(bs->type, "cutoff")] == 812.25f,
      "Bass: its sends by name (Verb's now 1, Delay's 0), its rack whole");
  DAW_TEST_ASSERT(bc && bc->input[1].track == 0 &&
                      strstr(warn, "sidechain from a track not brought"),
                  "its sidechain dropped, said so (%s)", warn);
  DAW_TEST_ASSERT(b && b->n_envs == 1 &&
                      b->envs[0]->param == DAW_MIXER_SEND + 1,
                  "its send's automation follows Verb");
  free(added);

  /* Kick and Bass with the source's Verb: the sidechain kept, the send
   * into the Verb that came along (a third return) */
  const size_t three[] = {1, 2, 3};
  n = daw_project_import(p, dir, three, 3, 0, &added, err, sizeof err, warn,
                         sizeof warn);
  const DAW_TRACK *k2 = n == 3 ? added[0] : NULL,
                  *b2 = n == 3 ? added[1] : NULL;
  DAW_TEST_ASSERT(
      k2 && b2 && added[2] == p->tracks[p->n_tracks - 1] &&
          daw_project_returns(p) == 3 && k2->parent == -1 &&
          b2->chain.mixer.send[2] == 0.5f && b2->chain.mixer.send[0] == 0.25f &&
          b2->chain.devices[1]->input[1].track == k2->id &&
          b2->chain.devices[1]->input[1].tap == DAW_TAP_POST_MIXER,
      "the sidechain from the Kick that came; the send into its Verb");
  free(added);

  /* nothing for a track that isn't there, or more returns than fit */
  const size_t tracks_before = p->n_tracks;
  const size_t bad[] = {1, 9};
  n = daw_project_import(p, dir, bad, 2, 0, &added, err, sizeof err, warn,
                         sizeof warn);
  DAW_TEST_ASSERT(n == -1 && !added && p->n_tracks == tracks_before &&
                      strstr(err, "no track 9"),
                  "a bad index: nothing added (%s)", err);

  /* a device of Bass's: its rack built into Keys' chain */
  const size_t path[] = {0};
  DAW_DEVICE *d =
      daw_project_import_device(p, dir, 2, path, 1, &p->tracks[0]->chain, 0, 0,
                                err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(d && p->tracks[0]->chain.n_devices == 1 &&
                      p->tracks[0]->chain.devices[0] == d &&
                      !strcmp(d->type->id, DAW_INSTRUMENT_RACK) &&
                      d->n_chains == 1,
                  "a rack from another project's track (%s)", d ? "" : err);
  const size_t deeper[] = {0, 0, 0};
  d = daw_project_import_device(p, dir, 2, deeper, 3, &p->tracks[0]->chain, 9,
                                0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(d && p->tracks[0]->chain.n_devices == 2 &&
                      !strcmp(d->type->id, "daw.synth"),
                  "the synth inside it, at the chain's end");
  d = daw_project_import_device(p, dir, 2, path, 2, &p->tracks[0]->chain, 0, 0,
                                err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(!d && p->tracks[0]->chain.n_devices == 2,
                  "a chain's path isn't a device's (%s)", err);

  daw_project_free(src);
  daw_project_free(p);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

/* a Granular's sample and knobs through a project's folder */
static void test_granular(void) {
  char tmp[] = "/tmp/daw_granular_XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char wav[512], dir[512], err[256], warn[512];
  snprintf(wav, sizeof wav, "%s/Grains.wav", tmp);
  snprintf(dir, sizeof dir, "%s/song", tmp);
  fx_wav(wav, RATE, RATE / 8, 55.0, 0.6, -1);
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "Grains", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.granular");
  d->data = daw_sample_load_ir(p, wav, err, sizeof err);
  DAW_TEST_ASSERT(d->data != NULL, "read whole: %s", err);
  const int pos = daw_param_index(d->type, "position");
  d->params[pos] = 42.0f;
  DAW_TEST_ASSERT(daw_project_save(p, dir, err, sizeof err), "saved: %s", err);
  DAW_PROJECT *q = daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(q && q->n_tracks == p->n_tracks, "loaded: %s", err);
  const DAW_DEVICE *e = q ? q->tracks[0]->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(e && !strcmp(e->type->id, "daw.granular") &&
                      e->params[pos] == 42.0f,
                  "a Granular's knobs back");
  const DAW_SAMPLE *smp = e ? e->data : NULL;
  DAW_TEST_ASSERT(smp && smp->frame_count == RATE / 8 && smp->all_channels,
                  "its sample back, whole");
  daw_project_free(p);
  daw_project_free(q);
  (void)!daw_test_rm_rf(tmp);
}

#define CHECK(c) DAW_TEST_ASSERT(c, #c)

/* an autosave: the project's text apart from its folder, restored whole */
static void test_autosave(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }
  char dir[512], err[256], warn[512], path[4096], old[4096], other[4096];
  char *state = getenv("XDG_STATE_HOME");
  state = state ? strdup(state) : NULL;
  setenv("XDG_STATE_HOME", tmp, 1);
  snprintf(dir, sizeof dir, "%s/Song", tmp);
  DAW_PROJECT *p = daw_utrk_import("data/utrk/fixture.utrk", err, sizeof err,
                                   warn, sizeof warn);
  time_t when;
  CHECK(p && daw_project_save(p, dir, err, sizeof err));
  CHECK(daw_autosave_path(dir, path, sizeof path));
  CHECK(daw_autosave_path(NULL, other, sizeof other));
  CHECK(strcmp(path, other) != 0);
  CHECK(!daw_autosave_pending(dir, old, sizeof old, &when));

  struct timespec before, after;
  char file[600];
  snprintf(file, sizeof file, "%s/project.json", dir);
  CHECK(!daw_os_mtime(file, &before));
  struct timespec pause = {0, 20000000};
  nanosleep(&pause, NULL); /* a later mtime than the save's */
  CHECK(daw_autosave_write(p, path, err, sizeof err));
  CHECK(!daw_os_mtime(file, &after));
  CHECK(before.tv_sec == after.tv_sec && before.tv_nsec == after.tv_nsec);

  CHECK(daw_autosave_pending(dir, old, sizeof old, &when));
  CHECK(when > 0);
  struct stat st;
  CHECK(stat(path, &st) != 0); /* aside: a new one can't overwrite it */
  /* not answered (the program quit at the question): asked again */
  CHECK(daw_autosave_pending(dir, other, sizeof other, &when));
  CHECK(!strcmp(old, other));
  DAW_PROJECT *q =
      daw_autosave_load(old, 0, err, sizeof err, warn, sizeof warn);
  CHECK(q != NULL);
  char *a = p ? daw_project_text(p, NULL, err, sizeof err) : NULL;
  char *b = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  CHECK(a && b && !strcmp(a, b));
  free(a);
  free(b);
  daw_project_free(q);

  /* answered: not asked again, a copy left */
  daw_autosave_answered(old);
  CHECK(!daw_autosave_pending(dir, other, sizeof other, &when));

  /* saved since: what's left is older, not offered */
  CHECK(daw_autosave_write(p, path, err, sizeof err));
  nanosleep(&pause, NULL);
  CHECK(daw_project_save(p, dir, err, sizeof err));
  CHECK(!daw_autosave_pending(dir, old, sizeof old, &when));

  DAW_HISTORY *h = daw_history_new(p, 4);
  if (h) {
    CHECK(!daw_history_dirty(h));
    daw_history_unsaved(h);
    CHECK(daw_history_dirty(h));
    daw_history_saved(h);
    CHECK(!daw_history_dirty(h));
    daw_history_free(h);
  }
  daw_project_free(p);
  if (state) {
    setenv("XDG_STATE_HOME", state, 1);
    free(state);
  } else {
    unsetenv("XDG_STATE_HOME");
  }
}

#undef CHECK

#ifndef CHECK
#define CHECK(x) DAW_TEST_ASSERT(x, "%s", #x)
#endif

/* name in dir, its bytes */
static void put_file(const char *dir, const char *name, const char *text) {
  char f[700];
  snprintf(f, sizeof f, "%s/%s", dir, name);
  FILE *o = fopen(f, "wb");
  if (o) {
    fputs(text, o);
    fclose(o);
  }
}

static int has_file(const char *dir, const char *name) {
  char f[700];
  struct stat st;
  snprintf(f, sizeof f, "%s/%s", dir, name);
  return !stat(f, &st);
}

/* project.json.bak is "one step back": the state files it names stay */
static void test_bak_states(void) {
  char dir[] = "/tmp/daw-bak-XXXXXX", sub[64], err[256];
  if (!mkdtemp(dir)) {
    return;
  }
  snprintf(sub, sizeof sub, "%s/plugins", dir);
  daw_os_mkdir(sub, 0755);
  put_file(dir, "plugins/before.vst3state", "x");
  put_file(dir, "plugins/nobody.vst3state", "x");
  put_file(dir, "project.json", "{\"state\": \"plugins/before.vst3state\"}");
  DAW_PROJECT *p = daw_project_new(48000);
  CHECK(daw_project_save(p, dir, err, sizeof err));
  CHECK(has_file(dir, "plugins/before.vst3state"));
  CHECK(!has_file(dir, "plugins/nobody.vst3state"));
  CHECK(daw_project_save(p, dir, err, sizeof err));
  CHECK(!has_file(dir, "plugins/before.vst3state")); /* two steps back */
  daw_project_free(p);
  CHECK(!daw_test_rm_rf(dir));
}

/* read to the byte: what a save accepts, a load takes back */
static void test_file_limit(void) {
  char dir[] = "/tmp/daw-limit-XXXXXX", f[64], err[256];
  if (!mkdtemp(dir)) {
    return;
  }
  snprintf(f, sizeof f, "%s/f", dir);
  enum { MAX = 65536 };
  static char body[MAX + 1];
  memset(body, 'x', sizeof body);
  for (size_t n = MAX - 4097; n <= MAX + 1; n += n < MAX - 1 ? 2049 : 1) {
    FILE *o = fopen(f, "wb");
    if (o) {
      fwrite(body, 1, n, o);
      fclose(o);
    }
    size_t len = 0;
    char *t = daw_file_bytes(f, MAX, &len, "a test", err, sizeof err);
    CHECK(n <= MAX ? t && len == n : !t);
    free(t);
  }
  remove(f);
  rmdir(dir);
}

/* a foreign project naming a file outside its folder as a plugin's state */
static void test_state_outside(void) {
  static const DAW_BRIDGE_PLUGIN plugin = {.bundle = "x", .cid = "x"};
  DAW_DEVICE_TYPE type = {.id = "test.plugged",
                          .name = "Plugged",
                          .role = DAW_ROLE_EFFECT,
                          .plugin = &plugin};
  CHECK(daw_device_type_add(&type));
  char dir[] = "/tmp/daw-outside-XXXXXX", err[256], warn[512], text[1024];
  if (!mkdtemp(dir)) {
    return;
  }
  const char *const paths[] = {"/etc/passwd", "plugins/../../x", "../x"};
  for (int i = 0; i < 3; i++) {
    warn[0] = '\0';
    snprintf(text, sizeof text,
             "{\"ctui-daw\": \"project\", \"version\": 1, \"rate\": 48000,"
             " \"length\": 960, \"tracks\": [{\"id\": 1, \"name\": \"S\","
             " \"kind\": \"midi\", \"chain\": {\"devices\": [{\"type\":"
             " \"test.plugged\", \"id\": 1, \"state\": \"%s\"}]}}]}",
             paths[i]);
    DAW_PROJECT *p =
        daw_project_parse(text, dir, 0, err, sizeof err, warn, sizeof warn);
    const DAW_BRIDGE_DATA *bd = p ? p->tracks[0]->chain.devices[0]->data : NULL;
    CHECK(bd && !bd->state && strstr(warn, "outside the project"));
    daw_project_free(p);
  }
  daw_device_type_remove(&type);
  rmdir(dir);
}

/* quit with unsaved changes: the autosave moved, not gone */
static void test_autosave_keep(void) {
  char tmp[] = "/tmp/daw-keep-XXXXXX", f[64], kept[64];
  if (!mkdtemp(tmp)) {
    return;
  }
  snprintf(f, sizeof f, "%s/a.json", tmp);
  snprintf(kept, sizeof kept, "%s/a.kept.json", tmp);
  put_file(tmp, "a.json", "{}");
  daw_autosave_keep(f);
  struct stat st;
  CHECK(stat(f, &st) && !stat(kept, &st));
  remove(kept);
  rmdir(tmp);
}

int main(void) {
  test_autosave();
  test_bak_states();
  test_file_limit();
  test_state_outside();
  test_autosave_keep();
  test_import();
  test_track_preset();
  test_track_preset_chain();
  test_library();
  test_muted();
  test_view();
  test_info();
  test_colors();
  test_clip_looks();
  test_automation();
  test_returns();
  test_return_into();
  test_inputs();
  test_midi_in();
  test_takes();
  test_audio();
  test_golden("fixture");
  test_golden("fixture-hot");
  test_folder();
  test_everything();
  test_missing();
  test_missing_clips();
  test_old_id();
  test_refused();
  test_granular();
  return daw_test_summary();
}
