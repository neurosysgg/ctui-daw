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

static char *text_of(const DAW_PROJECT *project, const char *dir) {
  char err[256];
  char *text = daw_project_text(project, dir, err, sizeof err);

  if (!text) {
    printf("    (%s)\n", err);
  }

  return text;
}

static DAW_PROJECT *parse(const char *text, const char *dir, char *warn,
                          size_t warnlen) {
  char err[256];
  DAW_PROJECT *project =
      daw_project_parse(text, dir, 0, err, sizeof err, warn, warnlen);

  if (!project) {
    printf("    (%s)\n", err);
  }

  return project;
}

/* the whole render (a second of tail), as floats; NULL on failure */
static float *render(const DAW_PROJECT *project, size_t *count) {
  DAW_RENDER render;
  char err[256];

  *count = 0;
  if (!daw_render_open(&render, project, 1000, err, sizeof err)) {
    printf("    render: %s\n", err);
    return NULL;
  }

  size_t cap = 1 << 16;
  size_t got;
  float *all = malloc(cap * 2 * sizeof(float));
  float buf[2 * 1024];

  while (all && (got = daw_render_next(&render, buf, 1024)) > 0) {
    if (*count + got > cap) {
      cap *= 2;
      float *a = realloc(all, cap * 2 * sizeof(float));

      if (!a) {
        free(all);
        all = NULL;
        break;
      }

      all = a;
    }

    memcpy(all + *count * 2, buf, got * 2 * sizeof(float));
    *count += got;
  }

  daw_render_close(&render);
  return all;
}

/* a and b render the same frames, to the bit */
static int same_render(const DAW_PROJECT *a, const DAW_PROJECT *b) {
  size_t count_a;
  size_t count_b;
  float *x = render(a, &count_a);
  float *y = render(b, &count_b);
  int same = x && y && count_a == count_b && count_a > 0 &&
             !memcmp(x, y, count_a * 2 * sizeof(float));

  free(x);
  free(y);
  return same;
}

static int exists(const char *path) {
  struct stat file_info;
  return !stat(path, &file_info);
}

static void test_golden(const char *name) {
  char path[256];
  char err[256];
  char warn[512];
  snprintf(path, sizeof path, "data/utrk/%s.utrk", name);
  DAW_PROJECT *project =
      daw_utrk_import(path, err, sizeof err, warn, sizeof warn);
  char *text = project ? text_of(project, NULL) : NULL;
  DAW_PROJECT *reloaded = text ? parse(text, NULL, warn, sizeof warn) : NULL;
  char *text2 = reloaded ? text_of(reloaded, NULL) : NULL;

  DAW_TEST_ASSERT(text && text2 && !strcmp(text, text2) && !warn[0],
                  "%s: its text read back writes the same text", name);
  DAW_TEST_ASSERT(reloaded && same_render(project, reloaded),
                  "%s: read back, it renders the same bits", name);
  free(text);
  free(text2);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_folder(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char dir[512];
  char moved[512];
  char file[600];
  char err[256];
  char warn[512];

  snprintf(dir, sizeof dir, "%s/Song", tmp);
  snprintf(moved, sizeof moved, "%s/Elsewhere", tmp);
  DAW_PROJECT *project = daw_utrk_import("data/utrk/fixture.utrk", err,
                                         sizeof err, warn, sizeof warn);
  int saved = project && daw_project_save(project, dir, err, sizeof err);

  snprintf(file, sizeof file, "%s/project.json", dir);
  DAW_TEST_ASSERT(saved && exists(file), "saved as Song/project.json (%s)",
                  saved ? "" : err);
  snprintf(file, sizeof file, "%s/samples/kick.wav", dir);
  DAW_TEST_ASSERT(exists(file), "the tracker voice's sample copied into "
                                "Song/samples/");
  char inside[600];
  snprintf(inside, sizeof inside, "%s/project.json", dir);
  DAW_PROJECT *reloaded =
      daw_project_load(inside, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(reloaded && !warn[0] && same_render(project, reloaded),
                  "loaded from its project.json: the same bits");
  char *text = text_of(project, dir);
  char *buf = reloaded ? text_of(reloaded, dir) : NULL;

  DAW_TEST_ASSERT(text && buf && !strcmp(text, buf) &&
                      strstr(text, "\"samples/kick.wav\""),
                  "its sample named relative to the folder, the same text "
                  "from the copy as from the original");
  free(text);
  free(buf);
  /* saved again: the copy there already is the same file */
  saved = reloaded && daw_project_save(reloaded, dir, err, sizeof err);
  snprintf(file, sizeof file, "%s/samples/kick-2.wav", dir);
  DAW_TEST_ASSERT(saved && !exists(file), "saved again: no second copy");
  daw_project_free(reloaded);
  /* the folder moved: it still plays */
  reloaded = rename(dir, moved) ? NULL
                                : daw_project_load(moved, 0, err, sizeof err,
                                                   warn, sizeof warn);
  DAW_TEST_ASSERT(reloaded && !warn[0] && same_render(project, reloaded),
                  "the folder moved and loaded by its name: the same bits");
  daw_project_free(reloaded);
  /* another file of the same name: a copy of its own */
  snprintf(file, sizeof file, "%s/samples/kick.wav", moved);
  FILE *stream = fopen(file, "wb");

  if (stream) {
    fputs("not that kick", stream);
    fclose(stream);
  }

  saved = daw_project_save(project, moved, err, sizeof err);
  snprintf(file, sizeof file, "%s/samples/kick-2.wav", moved);
  DAW_TEST_ASSERT(saved && exists(file),
                  "a different kick.wav there: copied as kick-2.wav");
  daw_project_free(project);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

/* everything the model has, once */
static DAW_PROJECT *everything(const char *wav) {
  DAW_PROJECT *project = daw_project_new(RATE);
  daw_tempo_map_set_meter(&project->tempo, 4 * 4 * DAW_PPQN,
                          daw_tempo_bpm(90500, RATE), 7, 8);
  daw_tempo_map_set_ramp(&project->tempo, 0, 1);
  project->tempo_lane = 1;
  project->reduced_latency = 1;
  project->length = 12 * 4 * DAW_PPQN;
  DAW_TRACK *grp = daw_track_add(project, "Drums \"bus\"", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(project, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  char err[256];
  DAW_KEYMAP *keymap = daw_folder_single(project, wav, 0, 1, err, sizeof err);

  daw_sampler_add(&kick->chain, keymap);
  kick->chain.mixer.volume = 0.7f;
  kick->chain.mixer.pan = -0.25f;
  grp->chain.mixer.solo = 1;
  daw_chain_add(&grp->chain, "daw.saturator");
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *synth =
      daw_chain_add(daw_rack_add_chain(rack, "saw"), "daw.synth");
  daw_device_set(synth, "cutoff", 812.25f);
  DAW_DEVICE *comp = daw_chain_add(&bass->chain, "daw.compressor");

  daw_device_route(comp, 1, kick, DAW_TAP_POST_MIXER);
  comp->bypass = 1;
  daw_macro_map(project, rack, 2, synth,
                (uint32_t)daw_param_index(synth->type, "res"));
  /* its modulators (d13): an LFO drawn by points onto the cutoff, an
   * envelope's slopes */
  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = DAW_MOD_DRAWN;
  const float pts[] = {3,    0.0f, -1.0f, 0.5f,  0.25f,
                       1.0f, 0.0f, 0.5f,  -0.5f, -0.25f};

  memcpy(&rack->params[DAW_RACK_MOD(0, DAW_MOD_POINTS)], pts, sizeof pts);
  daw_mod_route(rack, 0, synth,
                (uint32_t)daw_param_index(synth->type, "cutoff"), 0.3f);
  rack->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_ENV;
  rack->params[DAW_RACK_MOD(1, DAW_MOD_D_SLOPE)] = -0.75f;
  project->loop[0] = 4 * DAW_PPQN;
  project->loop[1] = 12 * DAW_PPQN;
  project->looping = 1;
  daw_chain_add(&project->master, "daw.limiter");
  DAW_MIDI_EVENT cc = {0, DAW_MIDI_CC, 3, 74, 0.5f, 0, 0, NULL};
  DAW_LEARN *learn = daw_learn_set(
      project, synth, (uint32_t)daw_param_index(synth->type, "cutoff"), &cc,
      NULL);
  learn->min = 400.0f;
  DAW_CLIP *clip = daw_clip_add(kick, 0, 4 * DAW_PPQN);

  for (int i = 0; i < 4; i++) {
    daw_clip_note(clip, i * DAW_PPQN, DAW_PPQN / 2, 36, 0.8f);
  }

  clip = daw_clip_add(bass, 2 * 4 * DAW_PPQN, 8 * DAW_PPQN);
  daw_clip_note(clip, 0, 3 * DAW_PPQN, 33, 1.0f);
  daw_clip_note(clip, 4 * DAW_PPQN, 2 * DAW_PPQN, 45, 0.33f);

  return project;
}

static void test_everything(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char wav_path[512];
  char dir[512];
  char err[256];
  char warn[512];

  snprintf(wav_path, sizeof wav_path, "%s/Kick.wav", tmp);
  fx_wav(wav_path, RATE, RATE / 8, 55.0, 0.6, -1);
  snprintf(dir, sizeof dir, "%s/All", tmp);
  DAW_PROJECT *project = everything(wav_path);
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded = text ? parse(text, NULL, warn, sizeof warn) : NULL;
  char *buf = reloaded ? text_of(reloaded, NULL) : NULL;

  DAW_TEST_ASSERT(text && buf && !strcmp(text, buf),
                  "groups, clips, notes, the tempo map, racks, a macro, a "
                  "sidechain, a learned controller: the same text back");
  DAW_TEST_ASSERT(
      reloaded && reloaded->tempo.n == project->tempo.n &&
          reloaded->tempo.segs[0].ramp && reloaded->tempo_lane &&
          reloaded->reduced_latency &&
          daw_tempo_map_next(&reloaded->tempo, reloaded->tempo.segs) ==
              &reloaded->tempo.segs[reloaded->tempo.n - 1] &&
          reloaded->tempo.segs[reloaded->tempo.n - 1].beats_per_bar == 7 &&
          reloaded->tempo.segs[reloaded->tempo.n - 1].beat_unit == 8 &&
          reloaded->tempo.segs[0].beat_unit == 4 &&
          reloaded->tracks[1]->parent == 0 &&
          reloaded->tracks[0]->kind == DAW_TRACK_GROUP &&
          !strcmp(reloaded->tracks[0]->name, "Drums \"bus\""),
      "the tempo ramping to its second point, in 7/8; the kick in its group");
  DAW_DEVICE *comp = reloaded ? reloaded->tracks[2]->chain.devices[1] : NULL;
  DAW_TEST_ASSERT(comp && comp->input[1].track == reloaded->tracks[1]->id &&
                      comp->input[1].tap == DAW_TAP_POST_MIXER && comp->bypass,
                  "the compressor keyed by the kick's new id, after its mixer");
  DAW_DEVICE *synth =
      reloaded ? reloaded->tracks[2]->chain.devices[0]->chains[0]->devices[0]
               : NULL;
  DAW_TEST_ASSERT(
      synth && reloaded->n_learn == 1 &&
          reloaded->learn[0].device == synth->id &&
          reloaded->learn[0].channel == 3 && reloaded->learn[0].number == 74 &&
          reloaded->learn[0].min == 400.0f &&
          daw_macro_of(reloaded, synth->id,
                       (uint32_t)daw_param_index(synth->type, "res"), NULL),
      "CC 74 on channel 4 learned onto the new synth's cutoff, its "
      "resonance on a macro");
  const DAW_DEVICE *reloaded_rack =
      reloaded ? reloaded->tracks[2]->chain.devices[0] : NULL;

  DAW_TEST_ASSERT(
      reloaded_rack && reloaded_rack->n_routes == 1 &&
          reloaded_rack->params[DAW_RACK_MOD(0, DAW_MOD_POINTS)] == 3.0f &&
          reloaded_rack->params[DAW_RACK_MOD(0, DAW_MOD_POINTS) + 9] ==
              -0.25f &&
          reloaded_rack->params[DAW_RACK_MOD(1, DAW_MOD_D_SLOPE)] == -0.75f,
      "the rack's drawn LFO's points, its envelope's slope");
  DAW_TEST_ASSERT(reloaded && reloaded->loop[0] == 4 * DAW_PPQN &&
                      reloaded->loop[1] == 12 * DAW_PPQN && reloaded->looping,
                  "the loop brace, on");
  DAW_TEST_ASSERT(reloaded && same_render(project, reloaded),
                  "and it renders the same bits");
  free(buf);
  daw_project_free(reloaded);
  /* the folder: the sampler's one file copied, named relative */
  int saved = daw_project_save(project, dir, err, sizeof err);
  char *cur = saved ? text_of(project, dir) : NULL;

  DAW_TEST_ASSERT(cur && strstr(cur, "\"path\": \"samples/Kick.wav\""),
                  "the sampler's one file (a pad) copied into samples/ (%s)",
                  saved ? "" : err);
  reloaded = daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(reloaded && !warn[0] && same_render(project, reloaded),
                  "loaded from the folder: the same bits");
  free(cur);
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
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
  DAW_PROJECT *project = parse(text, "/nonexistent", warn, sizeof warn);
  DAW_TEST_ASSERT(project && strstr(warn, "gone.sfz") &&
                      strstr(warn, "silent") && project->n_tracks == 2,
                  "a missing SFZ and a missing sample: loaded, each a warning");
  const DAW_KEYMAP *keymap =
      project ? project->tracks[0]->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(keymap && keymap->n_regions == 0 &&
                      keymap->source == DAW_KEYMAP_SFZ &&
                      !strcmp(keymap->path, "/nonexistent/libs/gone.sfz"),
                  "the sampler on an empty keymap that keeps its source");
  char *again = project ? text_of(project, "/nonexistent") : NULL;

  DAW_TEST_ASSERT(again && strstr(again, "\"path\": \"libs/gone.sfz\""),
                  "saved again, it still names it");
  free(again);
  daw_project_free(project);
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
  char warn[1024];
  char err[512] = "";
  char tmp[64];
  char file[128];
  char bak[128];
  DAW_PROJECT *project = parse(text, "/nonexistent", warn, sizeof warn);
  const DAW_TRACK *track =
      project && project->n_tracks ? project->tracks[0] : NULL;

  DAW_TEST_ASSERT(track && track->n_clips == 2 && track->clips[0]->sample &&
                      track->clips[0]->sample == track->clips[1]->sample &&
                      track->clips[0]->sample->missing,
                  "both clips kept on one stand-in");
  DAW_TEST_ASSERT(strstr(warn, "gone.wav"), "the file said in the warning");
  size_t lines = 0;

  for (const char *c = warn; *c; c++) {
    lines += *c == '\n';
  }

  DAW_TEST_ASSERT(lines == 1, "a line for the file (%zu)", lines);
  char *again = project ? text_of(project, "/nonexistent") : NULL;

  DAW_TEST_ASSERT(again && strstr(again, "\"sample\": \"samples/gone.wav\"") &&
                      strstr(again, "\"offset\": 5"),
                  "saved in its folder: named, its place kept");
  free(again);

  snprintf(tmp, sizeof tmp, "/tmp/daw-project-gone-%d", (int)getpid());
  DAW_TEST_ASSERT(project && daw_project_save(project, tmp, err, sizeof err),
                  "saved elsewhere: not stopped by it (%s)", err);
  snprintf(file, sizeof file, "%s/project.json", tmp);
  snprintf(bak, sizeof bak, "%s/project.json.bak", tmp);
  char *there = daw_file_text(file, 1 << 20, "", err, sizeof err);
  DAW_TEST_ASSERT(there && strstr(there, "/nonexistent/samples/gone.wav"),
                  "there it names the file where it was");
  struct stat file_info;
  DAW_TEST_ASSERT(stat(bak, &file_info) != 0, "no backup of nothing");
  DAW_TEST_ASSERT(project && daw_project_save(project, tmp, err, sizeof err) &&
                      stat(bak, &file_info) == 0,
                  "saved over itself: the last one kept");
  char *old = daw_file_text(bak, 1 << 20, "", err, sizeof err);

  DAW_TEST_ASSERT(old && there && !strcmp(old, there), "... whole");
  free(old);
  free(there);
  daw_project_free(project);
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
  DAW_PROJECT *project = parse(text, NULL, warn, sizeof warn);
  const DAW_DEVICE *device =
      project ? project->tracks[0]->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(device && !strcmp(device->type->id, "daw.multifx"),
                  "daw.serumfx loads as daw.multifx");
  char *title = project ? text_of(project, NULL) : NULL;

  DAW_TEST_ASSERT(title && strstr(title, "daw.multifx") &&
                      !strstr(title, "daw.serumfx"),
                  "... and saves under its name");
  free(title);
  daw_project_free(project);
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
    char err[256] = "";
    char warn[64];
    DAW_PROJECT *project = daw_project_parse(BAD[i].text, NULL, 0, err,
                                             sizeof err, warn, sizeof warn);

    DAW_TEST_ASSERT(!project && strstr(err, BAD[i].why), "refused: %s", err);
    daw_project_free(project);
  }

  char dir[4096];
  DAW_TEST_ASSERT(
      !daw_project_is("data/utrk", dir, sizeof dir) &&
          !daw_project_is("data/utrk/fixture.utrk", dir, sizeof dir),
      "a folder without project.json isn't a project");
  char tmp[] = "/tmp/daw-folder-XXXXXX";

  if (mkdtemp(tmp)) {
    char path[64];
    snprintf(path, sizeof path, "%s/notes.txt", tmp);
    const int empty = !daw_folder_used(tmp);
    FILE *fp = fopen(path, "w");

    if (fp) {
      fclose(fp);
    }

    DAW_TEST_ASSERT(empty && daw_folder_used(tmp) &&
                        !daw_folder_used("/nonexistent-daw-folder"),
                    "a folder with files in it is used, an empty or absent "
                    "one isn't (a save-as asks first)");
    remove(path);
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

  char cache[600];
  char src[600];
  char dir[600];
  char err[256];
  char warn[512] = "";

  snprintf(cache, sizeof cache, "%s/cache", tmp);
  setenv("XDG_CACHE_HOME", cache, 1);
  snprintf(src, sizeof src, "%s/take.wav", tmp);
  fx_wav(src, 44100, 44100, 330.0, 0.5, -1);
  snprintf(cache, sizeof cache, "%s/cache/ctui-daw/resampled", tmp);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_SAMPLE *sample = daw_clip_sample(project, src, cache, 0, err, sizeof err);
  DAW_TRACK *vox_track = daw_track_add(project, "Vox", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *clip = sample ? daw_clip_add_audio(vox_track, DAW_PPQN,
                                               DAW_PPQN * 2, sample, 1234, RATE)
                          : NULL;

  if (clip) {
    clip->gain = -4.5f;
    clip->fade_out = 2000;
    clip->curve_in = 0.4f;
    clip->curve_out = -0.25f;
    clip->warp = 1;
    clip->bpm_milli = 98500;
    clip->tonal = 1;
    clip->transpose = -350;
    clip->formants = 1;
    clip->fx = DAW_CLIP_REVERSE | DAW_CLIP_MONO;
    daw_clip_marker_add(clip, 480, 20000);
    daw_clip_marker_add(clip, 1440, 50000);
  }

  daw_chain_add(&vox_track->chain, "daw.eq8");
  project->length = DAW_PPQN * 4;
  snprintf(dir, sizeof dir, "%s/Song", tmp);
  int saved = clip && daw_project_save(project, dir, err, sizeof err);
  char *text = saved ? text_of(project, dir) : NULL;
  DAW_TEST_ASSERT(
      saved && text && strstr(text, "\"kind\": \"audio\"") &&
          strstr(text, "\"offset\": 1234, \"gain\": -4.5") &&
          strstr(text, "\"curve_in\": 0.4, \"curve_out\": -0.25") &&
          strstr(text, "\"tonal\": true, \"transpose\": -350, "
                       "\"formants\": true") &&
          strstr(text, "\"warp\": true, \"bpm_milli\": 98500") &&
          strstr(text, "\"markers\": [[480, 20000], [1440, 50000]]") &&
          strstr(text, "\"sample\": \"samples/take-"),
      "saved: an audio track, its clip, the converted copy "
      "named in samples/ (%s)",
      saved ? "" : err);
  DAW_PROJECT *reloaded =
      saved ? daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn)
            : NULL;
  DAW_CLIP *track =
      reloaded && reloaded->n_tracks ? reloaded->tracks[0]->clips[0] : NULL;
  DAW_TEST_ASSERT(
      reloaded && !warn[0] && reloaded->tracks[0]->kind == DAW_TRACK_AUDIO &&
          track && track->sample &&
          !strncmp(track->sample->path, dir, strlen(dir)) &&
          track->sample->total == sample->total && track->offset == 1234 &&
          track->warp && track->bpm_milli == 98500 && track->fade_out == 2000 &&
          track->curve_in == 0.4f && track->curve_out == -0.25f &&
          track->tonal && track->transpose == -350 && track->formants &&
          track->fx == (DAW_CLIP_REVERSE | DAW_CLIP_MONO) &&
          track->sample->peaks && track->n_markers == 2 &&
          track->markers[1].tick == 1440 && track->markers[1].frame == 50000,
      "loaded: the clip's sample from the folder's copy, its "
      "length and waveform");
  char *buf = reloaded ? text_of(reloaded, dir) : NULL;

  DAW_TEST_ASSERT(text && buf && !strcmp(text, buf) &&
                      same_render(project, reloaded),
                  "the same text, the same bits");
  free(text);
  free(buf);
  daw_project_free(reloaded);
  daw_project_free(project);

  if (daw_test_rm_rf(tmp) != 0) {
    printf("    (can't remove %s)\n", tmp);
  }
}

/* an audio track's input, monitoring and arm (d4a) back as they were;
 * a file from before them: no input, Auto */
static void test_inputs(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *vox_track = daw_track_add(project, "Vox", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *gtr_track = daw_track_add(project, "Gtr", DAW_TRACK_AUDIO, -1);

  daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  vox_track->input.source = strdup("alsa_input.usb-Generic \"io2\"");
  vox_track->input.channel = 1;
  vox_track->input.channels = 1;
  vox_track->monitor = DAW_MONITOR_IN;
  vox_track->arm = 1;
  gtr_track->monitor = DAW_MONITOR_OFF;
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qa = reloaded ? reloaded->tracks[0] : NULL;
  const DAW_TRACK *qb = reloaded ? reloaded->tracks[1] : NULL;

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
  daw_project_free(project);
  daw_project_free(reloaded);
  daw_project_free(old);
}

/* m3: a MIDI track's input, monitoring and arm; a default one says
 * nothing */
static void test_midi_in(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *bass_track = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *pads_track = daw_track_add(project, "Pads", DAW_TRACK_MIDI, -1);

  daw_track_add(project, "Plain", DAW_TRACK_MIDI, -1);
  bass_track->midi_in = strdup("TD-3:TD-3 MIDI 1");
  bass_track->midi_channel = 2;
  bass_track->monitor = DAW_MONITOR_IN;
  bass_track->arm = 1;
  keys_track->midi_in = strdup(DAW_MIDI_IN_KEYS);
  keys_track->monitor = DAW_MONITOR_OFF;
  pads_track->midi_channel = 16;
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *const *tracks =
      reloaded ? (const DAW_TRACK *const *)reloaded->tracks : NULL;

  DAW_TEST_ASSERT(tracks && tracks[0]->midi_in &&
                      !strcmp(tracks[0]->midi_in, "TD-3:TD-3 MIDI 1") &&
                      tracks[0]->midi_channel == 2 &&
                      tracks[0]->monitor == DAW_MONITOR_IN && tracks[0]->arm,
                  "a port and a channel, In, armed");
  DAW_TEST_ASSERT(tracks && tracks[1]->midi_in &&
                      !strcmp(tracks[1]->midi_in, DAW_MIDI_IN_KEYS) &&
                      !tracks[1]->midi_channel &&
                      tracks[1]->monitor == DAW_MONITOR_OFF &&
                      !tracks[1]->arm && !tracks[2]->midi_in &&
                      tracks[2]->midi_channel == 16,
                  "the keyboard alone, Off; every port's channel 16");
  DAW_TEST_ASSERT(tracks && !tracks[3]->midi_in && !tracks[3]->midi_channel &&
                      tracks[3]->monitor == DAW_MONITOR_AUTO && text &&
                      !strstr(strstr(text, "\"Plain\""), "midi_in") &&
                      !strstr(strstr(text, "\"Plain\""), "monitor"),
                  "every port's every channel, Auto: nothing said");
  char *again = reloaded ? text_of(reloaded, "/tmp") : NULL;

  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  free(text);
  free(again);
  daw_project_free(project);
  daw_project_free(reloaded);
}

/* take lanes (d4d): saved with their names and clips, shown or not */
static void test_takes(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *take_1_track = daw_take_add(keys_track, "Take 1");

  daw_clip_note(daw_clip_add(take_1_track, 0, 960), 0, 480, 60, 0.5f);
  daw_take_add(keys_track, "Take 4");
  keys_track->takes_shown = 1;
  daw_track_add(project, "Plain", DAW_TRACK_MIDI, -1);
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qk = reloaded ? reloaded->tracks[0] : NULL;
  DAW_TEST_ASSERT(
      qk && qk->n_takes == 2 && qk->takes_shown &&
          !strcmp(qk->takes[0]->name, "Take 1") &&
          !strcmp(qk->takes[1]->name, "Take 4") && qk->takes[0]->n_clips == 1 &&
          qk->takes[0]->clips[0]->n_notes == 1 &&
          qk->takes[0]->kind == DAW_TRACK_MIDI && !qk->takes[1]->n_clips,
      "the lanes back, their clips and notes, shown");
  char *again = reloaded ? text_of(reloaded, "/tmp") : NULL;

  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  DAW_TEST_ASSERT(text && !strstr(strstr(text, "\"Plain\""), "takes"),
                  "a track with none says nothing of them");
  free(text);
  free(again);
  daw_project_free(project);
  daw_project_free(reloaded);
}

/* d5b: return tracks, sends, pre, a drum rack's returns */
/* a return into a group: its group by the file's id, back by the new */
static void test_return_into(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_TRACK *pre_track = daw_track_add(project, "Pre", DAW_TRACK_GROUP, -1);
  daw_track_add(project, "Keys", DAW_TRACK_MIDI, 0);
  DAW_TRACK *verb_track = daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);

  daw_track_add(project, "Delay", DAW_TRACK_RETURN, -1);
  verb_track->into = pre_track->id;
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  DAW_TEST_ASSERT(reloaded && reloaded->n_tracks == 4 &&
                      reloaded->tracks[2]->into == reloaded->tracks[0]->id &&
                      !reloaded->tracks[3]->into &&
                      daw_track_up(reloaded, 2) == 0,
                  "Verb into Pre, Delay into the master");
  char *again = reloaded ? text_of(reloaded, "/tmp") : NULL;

  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  free(text);
  free(again);
  daw_project_free(reloaded);
  daw_project_free(project);
}

static void test_returns(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *drum = daw_chain_add(&keys_track->chain, DAW_DRUM_RACK);
  DAW_CHAIN *kick_chain = daw_rack_add_chain(drum, "Kick");
  DAW_CHAIN *room = daw_rack_add_return(drum, "Room");

  daw_chain_add(room, "udsp.clip");
  kick_chain->mixer.send[0] = 0.25f;
  room->pre = 1;
  DAW_TRACK *verb_track = daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);

  daw_track_add(project, "Delay", DAW_TRACK_RETURN, -1);
  verb_track->chain.pre = 1;
  verb_track->chain.mixer.send[1] = 0.5f;
  keys_track->chain.mixer.send[1] = 0.125f;
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qk = reloaded ? reloaded->tracks[0] : NULL;
  const DAW_DEVICE *reloaded_device =
      qk && qk->chain.n_devices ? qk->chain.devices[0] : NULL;

  DAW_TEST_ASSERT(
      reloaded && reloaded->n_tracks == 3 &&
          reloaded->tracks[1]->kind == DAW_TRACK_RETURN &&
          reloaded->tracks[1]->chain.pre && !reloaded->tracks[2]->chain.pre &&
          reloaded->tracks[1]->chain.mixer.send[1] == 0.5f && qk &&
          qk->chain.mixer.send[0] == 0.0f && qk->chain.mixer.send[1] == 0.125f,
      "the returns back, pre, the sends");
  DAW_TEST_ASSERT(reloaded_device && reloaded_device->n_returns == 1 &&
                      !strcmp(reloaded_device->returns[0]->name, "Room") &&
                      reloaded_device->returns[0]->pre &&
                      reloaded_device->returns[0]->n_devices == 1 &&
                      reloaded_device->chains[0]->mixer.send[0] == 0.25f,
                  "the drum rack's return, its device, the pad's send");
  char *again = reloaded ? text_of(reloaded, "/tmp") : NULL;

  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  DAW_TEST_ASSERT(text && !strstr(strstr(text, "\"Delay\""), "\"sends\"") &&
                      !strstr(strstr(text, "\"Delay\""), "\"pre\""),
                  "a chain with none says nothing of them");
  free(text);
  free(again);
  daw_project_free(project);
  daw_project_free(reloaded);
}

/* d5c: a device's lane and the mixer's, a curve, off, shown; an empty
 * one and one on a device gone left out */
static void test_automation(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *keys_track = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *gain = daw_chain_add(&keys_track->chain, "utrk.gain");
  DAW_ENVELOPE *level_env =
      daw_env_get(keys_track, DAW_AUTO_DEVICE, gain->id, 1);

  daw_env_insert(level_env, 0, 0.25f);
  daw_env_insert(level_env, 960, 0.75f);
  level_env->points[0].curve = -0.5f;
  daw_env_insert(level_env, 1920, 0.5f);
  level_env->points[1].shape = DAW_AUTO_STAIRS; /* tension 0: written */
  level_env->shown = 1;
  DAW_ENVELOPE *sd =
      daw_env_get(keys_track, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + 2);

  daw_env_insert(sd, 480, 0.5f);
  sd->off = 1;
  daw_env_get(keys_track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN); /* empty */
  DAW_ENVELOPE *gone = daw_env_get(keys_track, DAW_AUTO_DEVICE, 99999, 0);
  daw_env_insert(gone, 0, 0.5f);
  char warn[256] = "";
  char *text = text_of(project, "/tmp");
  DAW_PROJECT *reloaded = text ? parse(text, "/tmp", warn, sizeof warn) : NULL;
  const DAW_TRACK *qt = reloaded ? reloaded->tracks[0] : NULL;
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
  char *again = reloaded ? text_of(reloaded, "/tmp") : NULL;
  DAW_TEST_ASSERT(again && !strcmp(again, text), "the same text again");
  /* a later version's shape: read as a curve, its tension kept */
  char *later = text ? strdup(text) : NULL;
  char *at = later ? strstr(later, "\"stairs\"") : NULL;

  if (at) {
    memcpy(at, "\"spline\"", 8);
  }

  DAW_PROJECT *other = at ? parse(later, "/tmp", warn, sizeof warn) : NULL;
  const DAW_ENVELOPE *rl =
      other ? daw_env_find(other->tracks[0], DAW_AUTO_DEVICE,
                           other->tracks[0]->chain.devices[0]->id, 1)
            : NULL;

  DAW_TEST_ASSERT(rl && rl->n_points == 3 &&
                      rl->points[1].shape == DAW_AUTO_CURVE,
                  "an unknown shape: a curve");
  daw_project_free(other);
  free(later);
  free(text);
  free(again);
  daw_project_free(project);
  daw_project_free(reloaded);
}

/* the song's key and the views' grids (refinements round 2): saved only
 * when set, read back; a bad one left as new */
static void test_view(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char *plain = text_of(project, NULL);

  DAW_TEST_ASSERT(plain && !strstr(plain, "\"key\"") && !strstr(plain, "grids"),
                  "a new project's text has neither");
  project->key_root = 9;
  project->key_scale = daw_scale_find("Dorian");
  project->key_lock = 1;
  project->grid_roll = (DAW_GRIDSET){-2, 2, 1, 0};
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded = text ? parse(text, NULL, NULL, 0) : NULL;
  DAW_TEST_ASSERT(
      reloaded && reloaded->key_root == 9 &&
          reloaded->key_scale == project->key_scale && reloaded->key_lock &&
          reloaded->grid_roll.fixed == -2 && reloaded->grid_roll.triplet &&
          !reloaded->grid_roll.snap && reloaded->grid_arrange.width == 2 &&
          reloaded->grid_arrange.snap,
      "A Dorian, locked; the roll's grid fixed at 2 bars, triplets, "
      "no snap");
  char *text2 = reloaded ? text_of(reloaded, NULL) : NULL;

  DAW_TEST_ASSERT(text2 && !strcmp(text, text2), "the same text back");
  daw_project_free(reloaded);
  /* a grid that isn't one, a scale nobody knows: as new */
  char *bad = text ? malloc(strlen(text) + 16) : NULL;

  if (bad) {
    strcpy(bad, text);
    char *found = strstr(bad, "\"fixed\": -2");
    char *key = strstr(bad, "Dorian");

    if (found && key) {
      memcpy(found, "\"fixed\": -3", 11);
      memcpy(key, "Dorkan", 6);
    }

    reloaded = parse(bad, NULL, NULL, 0);
    DAW_TEST_ASSERT(reloaded && reloaded->grid_roll.fixed == 0 &&
                        reloaded->key_scale == 0,
                    "-3 bars: adaptive; an unknown scale: none");
    daw_project_free(reloaded);
  }

  free(bad);
  free(text);
  free(text2);
  free(plain);
  daw_project_free(project);
}

/* the song's info: "info" only when a field's set, each field back as
 * it was (a comment's lines, quotes, UTF-8), blanks trimmed, empty unset,
 * an unknown key and a value that isn't text left */
static void test_info(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char *plain = text_of(project, NULL);

  DAW_TEST_ASSERT(plain && !strstr(plain, "\"info\""),
                  "a new project's text has no info");
  daw_project_set_info(project, DAW_INFO_TITLE, "  Nacht \"Bus\"  ");
  daw_project_set_info(project, DAW_INFO_ARTIST, "Ünïcödé ✓");
  daw_project_set_info(project, DAW_INFO_COMMENT, "two\nlines\n");
  daw_project_set_info(project, DAW_INFO_GENRE, " \t ");
  daw_project_set_info(project, DAW_INFO_URL, "https://example.org");
  DAW_TEST_ASSERT(!strcmp(project->info[DAW_INFO_TITLE], "Nacht \"Bus\"") &&
                      !strcmp(project->info[DAW_INFO_COMMENT], "two\nlines") &&
                      !project->info[DAW_INFO_GENRE],
                  "trimmed; only blanks: unset");
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded = text ? parse(text, NULL, NULL, 0) : NULL;
  int same = reloaded != NULL;

  for (int i = 0; reloaded && i < DAW_INFO_FIELDS; i++) {
    same &= project->info[i] ? reloaded->info[i] &&
                                   !strcmp(project->info[i], reloaded->info[i])
                             : !reloaded->info[i];
  }

  DAW_TEST_ASSERT(same, "every field back as it was");
  char *text2 = reloaded ? text_of(reloaded, NULL) : NULL;

  DAW_TEST_ASSERT(text2 && !strcmp(text, text2), "the same text back");
  daw_project_free(reloaded);
  char *bad = text ? malloc(strlen(text) + 64) : NULL;
  char *at = bad ? (strcpy(bad, text), strstr(bad, "\"info\": {")) : NULL;

  if (at) {
    at += strlen("\"info\": {");
    const char *ins = "\"mood\": \"x\", \"year\": 2026, ";

    memmove(at + strlen(ins), at, strlen(at) + 1);
    memcpy(at, ins, strlen(ins));
    reloaded = parse(bad, NULL, NULL, 0);
    DAW_TEST_ASSERT(
        reloaded && !reloaded->info[DAW_INFO_YEAR] &&
            !strcmp(reloaded->info[DAW_INFO_URL], "https://example.org"),
        "an unknown key and a number for the year: left");
    daw_project_free(reloaded);
  }

  DAW_TEST_ASSERT(!strcmp(daw_info_key(DAW_INFO_COPYRIGHT), "copyright") &&
                      !daw_info_key(DAW_INFO_FIELDS),
                  "the keys");
  free(bad);
  free(text);
  free(text2);
  free(plain);
  daw_project_free(project);
}

/* a track's colour (session 97): "color": "#rrggbb" only when it has
 * one; a group's shown by its tracks without; text that isn't one none */
/* a clip's own name and colour: written only when set, kept by a split */
static void test_clip_looks(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *lead_track =
      project ? daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip =
      lead_track ? daw_clip_add(lead_track, 0, 4 * DAW_PPQN) : NULL;
  DAW_HISTORY *history = project ? daw_history_new(project, 8) : NULL;

  if (!clip || !history) {
    DAW_TEST_ASSERT(0, "the clip made");
    daw_history_free(history);
    daw_project_free(project);

    return;
  }

  char *plain = text_of(project, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"color\"") &&
                      !strstr(plain, "\"name\": \"Hook\""),
                  "none: not written");
  free(plain);
  snprintf(clip->name, sizeof clip->name, "Hook \"A\"");
  clip->color = 0x4fb8a8u | DAW_COLOR_SET;
  char err[256];
  char warn[256] = "";
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  const DAW_CLIP *track =
      reloaded && reloaded->n_tracks && reloaded->tracks[0]->n_clips
          ? reloaded->tracks[0]->clips[0]
          : NULL;

  DAW_TEST_ASSERT(track && !strcmp(track->name, clip->name) &&
                      track->color == clip->color,
                  "read back");
  free(text);
  daw_project_free(reloaded);
  daw_edit_begin(history, "Split", 0);
  DAW_CLIP *half =
      daw_arr_split(history, project, lead_track, clip, 2 * DAW_PPQN);

  daw_edit_end(history);
  DAW_TEST_ASSERT(
      half && lead_track->n_clips == 2 &&
          !strcmp(lead_track->clips[1]->name, lead_track->clips[0]->name) &&
          lead_track->clips[1]->color == lead_track->clips[0]->color,
      "a split's two halves keep them");
  daw_history_free(history);
  daw_project_free(project);
}

static void test_colors(void) {
  DAW_TEST_ASSERT(
      daw_color_parse("#E08a4F") == (0xe08a4fu | DAW_COLOR_SET) &&
          daw_color_parse("102030") == (0x102030u | DAW_COLOR_SET) &&
          !daw_color_parse("#12345") && !daw_color_parse("#1234567") &&
          !daw_color_parse("#12345g") && !daw_color_parse(NULL),
      "parsed: #rrggbb, the # optional; else none");
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *group_track = daw_track_add(project, "Group", DAW_TRACK_GROUP, -1);
  DAW_TRACK *in_track = daw_track_add(project, "In", DAW_TRACK_MIDI, 0);
  DAW_TRACK *own_track = daw_track_add(project, "Own", DAW_TRACK_MIDI, 0);
  DAW_TRACK *out_track = daw_track_add(project, "Out", DAW_TRACK_MIDI, -1);

  if (!group_track || !in_track || !own_track || !out_track) {
    DAW_TEST_ASSERT(0, "the tracks made");
    daw_project_free(project);
    return;
  }

  char *plain = text_of(project, NULL);
  DAW_TEST_ASSERT(plain && !strstr(plain, "\"color\""), "none: not written");
  group_track->color = 0x804020u | DAW_COLOR_SET;
  own_track->color = 0x00ff7fu | DAW_COLOR_SET;
  DAW_TEST_ASSERT(daw_track_color(project, 1) == group_track->color &&
                      daw_track_color(project, 2) == own_track->color &&
                      !daw_track_color(project, 3),
                  "shown: its own, else its group's, else none");
  own_track->lane_rows = 9;
  project->lane_zoom = 1;
  project->wave_log = 1;
  project->wave_zoom = 8.0f;
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded = text ? parse(text, NULL, NULL, 0) : NULL;

  DAW_TEST_ASSERT(reloaded && reloaded->tracks[2]->lane_rows == 9 &&
                      !reloaded->tracks[0]->lane_rows && reloaded->lane_zoom &&
                      reloaded->wave_log && reloaded->wave_zoom == 8.0f,
                  "a track's height and Auto Zoom saved and loaded back");
  DAW_TEST_ASSERT(text && strstr(text, "\"color\": \"#804020\"") && reloaded &&
                      reloaded->n_tracks == 4 &&
                      reloaded->tracks[0]->color == group_track->color &&
                      !reloaded->tracks[1]->color &&
                      reloaded->tracks[2]->color == own_track->color &&
                      !reloaded->tracks[3]->color,
                  "saved and loaded back");
  daw_project_free(reloaded);
  free(text);
  free(plain);
  daw_project_free(project);
}

/* a muted clip (session 91): "muted": true, only when it is */
static void test_muted(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *synth_track = daw_track_add(project, "Synth", DAW_TRACK_MIDI, -1);
  daw_clip_add(synth_track, 0, 960);
  DAW_CLIP *clip = daw_clip_add(synth_track, 960, 960);
  daw_clip_note(clip, 0, 240, 60, 0.8f);
  char *plain = text_of(project, NULL);
  clip->muted = 1;
  char *text = text_of(project, NULL);
  DAW_PROJECT *reloaded = text ? parse(text, NULL, NULL, 0) : NULL;

  DAW_TEST_ASSERT(plain && !strstr(plain, "muted") && text &&
                      strstr(text, "\"muted\": true"),
                  "written only for a muted clip");
  DAW_TEST_ASSERT(reloaded && reloaded->n_tracks == 1 &&
                      reloaded->tracks[0]->n_clips == 2 &&
                      !reloaded->tracks[0]->clips[0]->muted &&
                      reloaded->tracks[0]->clips[1]->muted &&
                      reloaded->tracks[0]->clips[1]->n_notes == 1,
                  "read back: muted, its notes kept");
  char *text2 = reloaded ? text_of(reloaded, NULL) : NULL;

  DAW_TEST_ASSERT(text2 && !strcmp(text, text2), "the same text back");
  free(plain);
  free(text);
  free(text2);
  daw_project_free(reloaded);
  daw_project_free(project);
}

/* the library's l1: another project's tracks and devices read into this
 * one -- a group with its tracks, sends by the returns' names, a return
 * brought along, sidechains kept only with their source, automation of
 * a send following it; a bad index adds nothing */
/* a track preset: the sound, sends by name, a group's tracks with it */
static void test_track_preset(void) {
  char err[256];
  char warn[1024];
  DAW_PROJECT *src = daw_project_new(RATE);
  DAW_TRACK *drums_track = daw_track_add(src, "Drums", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(src, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(src, "Bass", DAW_TRACK_MIDI, -1);

  daw_track_add(src, "Verb", DAW_TRACK_RETURN, -1);
  daw_track_add(src, "Echo", DAW_TRACK_RETURN, -1);
  drums_track->color = DAW_COLOR_SET | 0x123456u;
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
  DAW_PROJECT *project = daw_project_new(RATE);
  daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);
  DAW_TRACK **added = NULL;
  int count = daw_track_preset_load(project, text, 0, &added, err, sizeof err,
                                    warn, sizeof warn);

  DAW_TEST_ASSERT(count == 2, "the group and its track (%d, %s)", count,
                  count < 0 ? err : "");
  if (count == 2) {
    const DAW_TRACK *group = added[0];
    const DAW_TRACK *track = added[1];

    DAW_TEST_ASSERT(!strcmp(group->name, "Drums") &&
                        group->color == drums_track->color,
                    "the group, its colour");
    DAW_TEST_ASSERT(track->parent == daw_track_index(project, group),
                    "its track in it");
    DAW_TEST_ASSERT(track->chain.mixer.send[0] == 0.5f &&
                        track->chain.mixer.send[1] == 0.0f,
                    "the send by the return's name");
    DAW_TEST_ASSERT(track->chain.mixer.volume == 0.75f, "the mixer");
    DAW_TEST_ASSERT(track->chain.n_devices == 2 &&
                        track->chain.devices[0]->params[daw_param_index(
                            track->chain.devices[0]->type, "cutoff")] ==
                            812.25f,
                    "the chain");
    DAW_TEST_ASSERT(!track->n_clips && !track->arm, "no clips, not armed");
    DAW_TEST_ASSERT(strstr(warn, "Echo") != NULL, "the lost send said (%s)",
                    warn);
  }

  free(added);
  DAW_TEST_ASSERT(daw_track_preset_load(project, "{}", 0, &added, err,
                                        sizeof err, warn, sizeof warn) == -1 &&
                      !added,
                  "what isn't one refused");
  free(text);

  /* a whole group's sidechain inside the preset is kept */
  daw_device_route(comp, 1, kick, DAW_TAP_POST_FX);
  text = daw_track_preset_text(src, which, 1, err, sizeof err);
  DAW_TEST_ASSERT(text && strstr(text, "inputs"),
                  "a sidechain of its own kept");
  free(text);
  daw_project_free(project);
  daw_project_free(src);
}

/* a track preset's devices into a track there already: its effects
 * alone after the one given, the whole chain onto a MIDI track without
 * an instrument; nothing of a bad one */
static void test_track_preset_chain(void) {
  char err[256];
  char warn[1024];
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

  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *verb_track = daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);

  daw_chain_add(&verb_track->chain, "daw.utility");
  daw_chain_add(&verb_track->chain, "daw.saturator");
  const size_t tracks = project->n_tracks;
  int count = daw_track_preset_chain(project, text, 0, &verb_track->chain, 1, 0,
                                     err, sizeof err, warn, sizeof warn);

  DAW_TEST_ASSERT(count == 2 && verb_track->chain.n_devices == 4,
                  "its two effects into the return (%d, %s)", count,
                  count < 0 ? err : "");
  if (count == 2) {
    const DAW_DEVICE *device = verb_track->chain.devices[1];
    DAW_TEST_ASSERT(
        !strcmp(device->type->id, "daw.compressor") &&
            device->params[daw_param_index(device->type, "ratio")] == 6.0f &&
            !strcmp(verb_track->chain.devices[2]->type->id, "daw.reverb") &&
            !strcmp(verb_track->chain.devices[3]->type->id, "daw.saturator"),
        "after the one given, in order, its values");
  }

  DAW_TEST_ASSERT(strstr(warn, "2 devices left out") != NULL,
                  "what plays notes said (%s)", warn);
  DAW_TEST_ASSERT(project->n_tracks == tracks, "no track added");

  DAW_TRACK *keys = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  count = daw_track_preset_chain(project, text, 0, &keys->chain, 0, 1, err,
                                 sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(count == 4 && keys->chain.n_devices == 4 &&
                      !strcmp(keys->chain.devices[1]->type->id, "daw.synth") &&
                      !warn[0],
                  "the whole chain onto a MIDI track (%d, %s)", count, warn);

  const size_t before = verb_track->chain.n_devices;
  DAW_TEST_ASSERT(daw_track_preset_chain(project, "{\"ctui-daw\": \"preset\"}",
                                         0, &verb_track->chain, 0, 0, err,
                                         sizeof err, warn, sizeof warn) == -1 &&
                      verb_track->chain.n_devices == before,
                  "a device's preset refused, nothing added");
  free(text);
  daw_project_free(project);
  daw_project_free(src);
}

/* the library: three projects, one rack of two effects in each and a
 * track; a frequency keyed to each song, the next an octave below it */
static void library_song(const char *root, const char *name, float hz,
                         float amount) {
  char dir[512];
  char err[256];
  snprintf(dir, sizeof dir, "%s/%s", root, name);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *insert_3_track =
      daw_track_add(project, "Insert 3", DAW_TRACK_MIDI, -1);
  DAW_TRACK *bass_track = daw_track_add(project, "BASS", DAW_TRACK_MIDI, -1);

  daw_chain_add(&insert_3_track->chain, "daw.saturator");
  daw_chain_add(&bass_track->chain, "daw.utility");
  DAW_DEVICE *disperser = daw_chain_add(&bass_track->chain, "daw.disperser");
  DAW_DEVICE *disperser_device =
      daw_chain_add(&bass_track->chain, "daw.disperser");

  daw_device_set(disperser, "frequency", hz);
  daw_device_set(disperser_device, "frequency", hz / 2.0f);
  daw_device_set(daw_chain_add(&bass_track->chain, "daw.reverb"), "dry/wet",
                 amount);
  daw_project_save(project, dir, err, sizeof err);
  daw_project_free(project);
}

static void test_library(void) {
  char tmp[] = "/tmp/daw-library-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char cache[512];
  char presets[512];
  char err[256];
  char warn[1024];
  char path[1024];

  snprintf(cache, sizeof cache, "%s/cache/library.json", tmp);
  snprintf(presets, sizeof presets, "%s/presets", tmp);
  char root[512];

  snprintf(root, sizeof root, "%s/songs", tmp);
  /* a little off a note, as set by ear */
  library_song(root, "A", 1244.5f, 40.0f);
  library_song(root, "B", 1250.0f, 40.0f);
  library_song(root, "C", 1480.0f, 40.0f);
  library_song(root, "D", 1760.0f, 40.0f);
  DAW_LIBRARY *library = daw_library_scan(root, cache, err, sizeof err);

  DAW_TEST_ASSERT(library != NULL, "scanned (%s)", library ? "" : err);
  if (!library) {
    return;
  }

  DAW_TEST_ASSERT(library->projects == 4 && library->read == 4, "all read");
  daw_library_free(library);
  library = daw_library_scan(root, cache, err, sizeof err);
  DAW_TEST_ASSERT(library && library->read == 0, "again: from the cache");
  const DAW_LIB_CANDIDATE *track = NULL;
  const DAW_LIB_CANDIDATE *run = NULL;

  for (size_t i = 0; library && i < library->n; i++) {
    const DAW_LIB_CANDIDATE *candidate = &library->c[i];
    track = candidate->kind == DAW_LIB_TRACK ? candidate : track;
    run = candidate->kind == DAW_LIB_RUN && candidate->devices == 2 ? candidate
                                                                    : run;
  }

  DAW_TEST_ASSERT(track && !strcmp(track->name, "BASS"),
                  "the track by its name (%s)", track ? track->name : "");
  DAW_TEST_ASSERT(track && track->n_projects == 4 && track->n_variants == 4,
                  "in four projects, each its own");

  if (!track) {
    daw_library_free(library);
    return;
  }

  DAW_LIB_VARY other_vary;
  const int vary = daw_library_vary(track, &other_vary, err, sizeof err);

  DAW_TEST_ASSERT(vary, "what varies (%s)", vary ? "" : err);
  DAW_TEST_ASSERT(vary && other_vary.varying == 2 && other_vary.n == 1,
                  "two parameters, one macro (%zu, %zu)", other_vary.varying,
                  other_vary.n);

  if (vary && other_vary.n == 1) {
    const DAW_LIB_MACRO *lib_macro = &other_vary.m[0];
    DAW_TEST_ASSERT(!strcmp(lib_macro->name, "Key") && lib_macro->pitch &&
                        lib_macro->n_targets == 2,
                    "a key, two targets (%s)", lib_macro->name);
    DAW_TEST_ASSERT(
        fabsf(lib_macro->targets[0].max / lib_macro->targets[1].max - 2.0f) <
            1e-3f,
        "the octave kept");
    DAW_TEST_ASSERT(lib_macro->semitones >= 12, "every key reachable");
    DAW_TEST_ASSERT(fabsf(lib_macro->targets[0].value - 1244.51f) < 0.1f,
                    "the common value, on a note (%f)",
                    (double)lib_macro->targets[0].value);
    const int saved =
        daw_library_save(track, &other_vary, presets, "Bass", path, sizeof path,
                         err, sizeof err, warn, sizeof warn);
    DAW_TEST_ASSERT(saved, "saved (%s)", saved ? "" : err);
    char *text = saved ? daw_preset_read(path, err, sizeof err) : NULL;
    DAW_PROJECT *project = daw_project_new(RATE);
    DAW_TRACK **added = NULL;
    const int count = text
                          ? daw_track_preset_load(project, text, 0, &added, err,
                                                  sizeof err, warn, sizeof warn)
                          : -1;

    DAW_TEST_ASSERT(count == 1, "the preset loads (%d)", count);
    if (count == 1) {
      const DAW_CHAIN *chain = &added[0]->chain;
      DAW_TEST_ASSERT(chain->n_devices == 3, "the two in one rack (%zu)",
                      chain->n_devices);
      const DAW_DEVICE *rack = chain->devices[1];

      DAW_TEST_ASSERT(rack->n_chains == 1 && rack->chains[0]->n_devices == 2 &&
                          rack->n_maps == 2 && (rack->macro_notes & 1) &&
                          !strcmp(rack->macro_name[0], "Key"),
                      "a rack with a named macro of notes");
    }

    free(added);
    free(text);
    daw_project_free(project);
  }

  if (vary) {
    daw_library_vary_free(&other_vary);
  }

  /* the dispersers alone, a run: a rack of them */
  DAW_LIB_VARY rv;
  if (run && daw_library_vary(run, &rv, err, sizeof err)) {
    const int ok = daw_library_save(run, &rv, presets, "Run", path, sizeof path,
                                    err, sizeof err, warn, sizeof warn);
    DAW_TEST_ASSERT(ok, "a run saved (%s)", ok ? "" : err);
    char *text = ok ? daw_preset_read(path, err, sizeof err) : NULL;
    DAW_PROJECT *project = daw_project_new(RATE);
    DAW_TRACK *track_t = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *device = text ? daw_preset_build(project, &track_t->chain, 0,
                                                 text, 0, err, sizeof err)
                              : NULL;

    DAW_TEST_ASSERT(device && device->n_chains == 1 &&
                        device->chains[0]->n_devices == 2,
                    "it builds as a rack of two");
    free(text);
    daw_project_free(project);
    daw_library_vary_free(&rv);
  }

  DAW_TEST_ASSERT(run != NULL, "the run found");
  daw_library_free(library);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "cleaned up");
}

static void test_import(void) {
  char tmp[] = "/tmp/daw-import-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char dir[512];
  char err[256];
  char warn[1024];
  snprintf(dir, sizeof dir, "%s/Source", tmp);
  /* the source: Drums (a group) > Kick; Bass, sidechained from Kick,
   * sending into Verb; the returns Verb and Delay */
  DAW_PROJECT *src = daw_project_new(RATE);
  DAW_TRACK *drums_track = daw_track_add(src, "Drums", DAW_TRACK_GROUP, -1);
  DAW_TRACK *kick = daw_track_add(src, "Kick", DAW_TRACK_MIDI, 0);
  DAW_TRACK *bass = daw_track_add(src, "Bass", DAW_TRACK_MIDI, -1);
  DAW_TRACK *verb = daw_track_add(src, "Verb", DAW_TRACK_RETURN, -1);

  daw_track_add(src, "Delay", DAW_TRACK_RETURN, -1);
  daw_chain_add(&drums_track->chain, "daw.saturator");
  daw_clip_note(daw_clip_add(kick, 0, 960), 0, 240, 36, 1.0f);
  DAW_DEVICE *rack = daw_chain_add(&bass->chain, DAW_INSTRUMENT_RACK);
  DAW_DEVICE *synth =
      daw_chain_add(daw_rack_add_chain(rack, "saw"), "daw.synth");
  daw_device_set(synth, "cutoff", 812.25f);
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
  DAW_PROJECT *project = daw_project_new(RATE);
  daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  daw_track_add(project, "Delay", DAW_TRACK_RETURN, -1);
  daw_track_add(project, "Verb", DAW_TRACK_RETURN, -1);
  DAW_TRACK **added = NULL;
  const size_t drums[] = {0};
  int count = daw_project_import(project, dir, drums, 1, 0, &added, err,
                                 sizeof err, warn, sizeof warn);

  DAW_TEST_ASSERT(
      count == 2 && project->n_tracks == 5 && added[0] == project->tracks[1] &&
          added[1] == project->tracks[2] &&
          !strcmp(project->tracks[1]->name, "Drums") &&
          project->tracks[1]->kind == DAW_TRACK_GROUP &&
          project->tracks[1]->chain.n_devices == 1 &&
          !strcmp(project->tracks[2]->name, "Kick") &&
          project->tracks[2]->parent == 1 && project->tracks[2]->n_clips == 1 &&
          project->tracks[2]->clips[0]->n_notes == 1 &&
          project->tracks[2]->id != kick->id,
      "a group brings its track, after this one's, before the returns (%s)",
      count < 0 ? err : warn);
  free(added);

  /* Bass alone: its sends follow the names (Verb is this one's second),
   * its sidechain's source didn't come */
  const size_t only_bass[] = {2};
  count = daw_project_import(project, dir, only_bass, 1, 0, &added, err,
                             sizeof err, warn, sizeof warn);
  const DAW_TRACK *track = count == 1 ? added[0] : NULL;
  const DAW_DEVICE *bc =
      track && track->chain.n_devices == 2 ? track->chain.devices[1] : NULL;
  const DAW_DEVICE *bs =
      track && track->chain.n_devices == 2 &&
              track->chain.devices[0]->n_chains == 1 &&
              track->chain.devices[0]->chains[0]->n_devices == 1
          ? track->chain.devices[0]->chains[0]->devices[0]
          : NULL;

  DAW_TEST_ASSERT(
      track && project->tracks[3] == track &&
          track->chain.mixer.send[0] == 0.25f &&
          track->chain.mixer.send[1] == 0.5f && bs &&
          bs->params[daw_param_index(bs->type, "cutoff")] == 812.25f,
      "Bass: its sends by name (Verb's now 1, Delay's 0), its rack whole");
  DAW_TEST_ASSERT(bc && bc->input[1].track == 0 &&
                      strstr(warn, "sidechain from a track not brought"),
                  "its sidechain dropped, said so (%s)", warn);
  DAW_TEST_ASSERT(track && track->n_envs == 1 &&
                      track->envs[0]->param == DAW_MIXER_SEND + 1,
                  "its send's automation follows Verb");
  free(added);

  /* Kick and Bass with the source's Verb: the sidechain kept, the send
   * into the Verb that came along (a third return) */
  const size_t three[] = {1, 2, 3};
  count = daw_project_import(project, dir, three, 3, 0, &added, err, sizeof err,
                             warn, sizeof warn);
  const DAW_TRACK *other_track = count == 3 ? added[0] : NULL;
  const DAW_TRACK *this_track = count == 3 ? added[1] : NULL;

  DAW_TEST_ASSERT(
      other_track && this_track &&
          added[2] == project->tracks[project->n_tracks - 1] &&
          daw_project_returns(project) == 3 && other_track->parent == -1 &&
          this_track->chain.mixer.send[2] == 0.5f &&
          this_track->chain.mixer.send[0] == 0.25f &&
          this_track->chain.devices[1]->input[1].track == other_track->id &&
          this_track->chain.devices[1]->input[1].tap == DAW_TAP_POST_MIXER,
      "the sidechain from the Kick that came; the send into its Verb");
  free(added);

  /* nothing for a track that isn't there, or more returns than fit */
  const size_t tracks_before = project->n_tracks;
  const size_t bad[] = {1, 9};

  count = daw_project_import(project, dir, bad, 2, 0, &added, err, sizeof err,
                             warn, sizeof warn);
  DAW_TEST_ASSERT(count == -1 && !added && project->n_tracks == tracks_before &&
                      strstr(err, "no track 9"),
                  "a bad index: nothing added (%s)", err);

  /* a device of Bass's: its rack built into Keys' chain */
  const size_t path[] = {0};
  DAW_DEVICE *device = daw_project_import_device(
      project, dir, 2, path, 1, &project->tracks[0]->chain, 0, 0, err,
      sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(device && project->tracks[0]->chain.n_devices == 1 &&
                      project->tracks[0]->chain.devices[0] == device &&
                      !strcmp(device->type->id, DAW_INSTRUMENT_RACK) &&
                      device->n_chains == 1,
                  "a rack from another project's track (%s)",
                  device ? "" : err);
  const size_t deeper[] = {0, 0, 0};

  device = daw_project_import_device(project, dir, 2, deeper, 3,
                                     &project->tracks[0]->chain, 9, 0, err,
                                     sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(device && project->tracks[0]->chain.n_devices == 2 &&
                      !strcmp(device->type->id, "daw.synth"),
                  "the synth inside it, at the chain's end");
  device = daw_project_import_device(project, dir, 2, path, 2,
                                     &project->tracks[0]->chain, 0, 0, err,
                                     sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(!device && project->tracks[0]->chain.n_devices == 2,
                  "a chain's path isn't a device's (%s)", err);

  daw_project_free(src);
  daw_project_free(project);
  DAW_TEST_ASSERT(daw_test_rm_rf(tmp) == 0, "(cleaned up)");
}

/* a Granular's sample and knobs through a project's folder */
static void test_granular(void) {
  char tmp[] = "/tmp/daw_granular_XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char wav_path[512];
  char dir[512];
  char err[256];
  char warn[512];

  snprintf(wav_path, sizeof wav_path, "%s/Grains.wav", tmp);
  snprintf(dir, sizeof dir, "%s/song", tmp);
  fx_wav(wav_path, RATE, RATE / 8, 55.0, 0.6, -1);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *grains_track =
      daw_track_add(project, "Grains", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *granular = daw_chain_add(&grains_track->chain, "daw.granular");

  granular->data = daw_sample_load_ir(project, wav_path, err, sizeof err);
  DAW_TEST_ASSERT(granular->data != NULL, "read whole: %s", err);
  const int pos = daw_param_index(granular->type, "position");

  granular->params[pos] = 42.0f;
  DAW_TEST_ASSERT(daw_project_save(project, dir, err, sizeof err), "saved: %s",
                  err);
  DAW_PROJECT *reloaded =
      daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(reloaded && reloaded->n_tracks == project->n_tracks,
                  "loaded: %s", err);
  const DAW_DEVICE *device =
      reloaded ? reloaded->tracks[0]->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(device && !strcmp(device->type->id, "daw.granular") &&
                      device->params[pos] == 42.0f,
                  "a Granular's knobs back");
  const DAW_SAMPLE *sample = device ? device->data : NULL;

  DAW_TEST_ASSERT(sample && sample->frame_count == RATE / 8 &&
                      sample->all_channels,
                  "its sample back, whole");
  daw_project_free(project);
  daw_project_free(reloaded);
  (void)!daw_test_rm_rf(tmp);
}

#define CHECK(c) DAW_TEST_ASSERT(c, #c)

/* an autosave: the project's text apart from its folder, restored whole */
static void test_autosave(void) {
  char tmp[] = "/tmp/daw-project-XXXXXX";
  if (!mkdtemp(tmp)) {
    return;
  }

  char dir[512];
  char err[256];
  char warn[512];
  char path[4096];
  char old[4096];
  char other[4096];
  char *state = getenv("XDG_STATE_HOME");

  state = state ? strdup(state) : NULL;
  setenv("XDG_STATE_HOME", tmp, 1);
  snprintf(dir, sizeof dir, "%s/Song", tmp);
  DAW_PROJECT *project = daw_utrk_import("data/utrk/fixture.utrk", err,
                                         sizeof err, warn, sizeof warn);
  time_t when;

  CHECK(project && daw_project_save(project, dir, err, sizeof err));
  CHECK(daw_autosave_path(dir, path, sizeof path));
  CHECK(daw_autosave_path(NULL, other, sizeof other));
  CHECK(strcmp(path, other) != 0);
  CHECK(!daw_autosave_pending(dir, old, sizeof old, &when));

  struct timespec before;
  struct timespec after;
  char file[600];

  snprintf(file, sizeof file, "%s/project.json", dir);
  CHECK(!daw_os_mtime(file, &before));
  struct timespec pause = {0, 20000000};

  nanosleep(&pause, NULL); /* a later mtime than the save's */
  CHECK(daw_autosave_write(project, path, err, sizeof err));
  CHECK(!daw_os_mtime(file, &after));
  CHECK(before.tv_sec == after.tv_sec && before.tv_nsec == after.tv_nsec);

  CHECK(daw_autosave_pending(dir, old, sizeof old, &when));
  CHECK(when > 0);
  struct stat file_info;
  CHECK(stat(path, &file_info) != 0); /* aside: a new one can't overwrite it */
  /* not answered (the program quit at the question): asked again */
  CHECK(daw_autosave_pending(dir, other, sizeof other, &when));
  CHECK(!strcmp(old, other));
  DAW_PROJECT *reloaded =
      daw_autosave_load(old, 0, err, sizeof err, warn, sizeof warn);
  CHECK(reloaded != NULL);
  char *text =
      project ? daw_project_text(project, NULL, err, sizeof err) : NULL;
  char *buf =
      reloaded ? daw_project_text(reloaded, NULL, err, sizeof err) : NULL;

  CHECK(text && buf && !strcmp(text, buf));
  free(text);
  free(buf);
  daw_project_free(reloaded);

  /* answered: not asked again, a copy left */
  daw_autosave_answered(old);
  CHECK(!daw_autosave_pending(dir, other, sizeof other, &when));

  /* saved since: what's left is older, not offered */
  CHECK(daw_autosave_write(project, path, err, sizeof err));
  nanosleep(&pause, NULL);
  CHECK(daw_project_save(project, dir, err, sizeof err));
  CHECK(!daw_autosave_pending(dir, old, sizeof old, &when));

  DAW_HISTORY *history = daw_history_new(project, 4);
  if (history) {
    CHECK(!daw_history_dirty(history));
    daw_history_unsaved(history);
    CHECK(daw_history_dirty(history));
    daw_history_saved(history);
    CHECK(!daw_history_dirty(history));
    daw_history_free(history);
  }

  daw_project_free(project);
  if (state) {
    setenv("XDG_STATE_HOME", state, 1);
    free(state);
  }

  else {
    unsetenv("XDG_STATE_HOME");
  }
}

#undef CHECK

#ifndef CHECK
#define CHECK(x) DAW_TEST_ASSERT(x, "%s", #x)
#endif

/* name in dir, its bytes */
static void put_file(const char *dir, const char *name, const char *text) {
  char path[700];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *file = fopen(path, "wb");

  if (file) {
    fputs(text, file);
    fclose(file);
  }
}

static int has_file(const char *dir, const char *name) {
  char path[700];
  struct stat file_info;

  snprintf(path, sizeof path, "%s/%s", dir, name);
  return !stat(path, &file_info);
}

/* project.json.bak is "one step back": the state files it names stay */
static void test_bak_states(void) {
  char dir[] = "/tmp/daw-bak-XXXXXX";
  char sub[64];
  char err[256];

  if (!mkdtemp(dir)) {
    return;
  }

  snprintf(sub, sizeof sub, "%s/plugins", dir);
  daw_os_mkdir(sub, 0755);
  put_file(dir, "plugins/before.vst3state", "x");
  put_file(dir, "plugins/nobody.vst3state", "x");
  put_file(dir, "project.json", "{\"state\": \"plugins/before.vst3state\"}");
  DAW_PROJECT *project = daw_project_new(48000);

  CHECK(daw_project_save(project, dir, err, sizeof err));
  CHECK(has_file(dir, "plugins/before.vst3state"));
  CHECK(!has_file(dir, "plugins/nobody.vst3state"));
  CHECK(daw_project_save(project, dir, err, sizeof err));
  CHECK(!has_file(dir, "plugins/before.vst3state")); /* two steps back */
  daw_project_free(project);
  CHECK(!daw_test_rm_rf(dir));
}

/* read to the byte: what a save accepts, a load takes back */
static void test_file_limit(void) {
  char dir[] = "/tmp/daw-limit-XXXXXX";
  char path[64];
  char err[256];

  if (!mkdtemp(dir)) {
    return;
  }

  snprintf(path, sizeof path, "%s/f", dir);
  enum { MAX = 65536 };
  static char body[MAX + 1];

  memset(body, 'x', sizeof body);
  for (size_t count = MAX - 4097; count <= MAX + 1;
       count += count < MAX - 1 ? 2049 : 1) {
    FILE *file = fopen(path, "wb");
    if (file) {
      fwrite(body, 1, count, file);
      fclose(file);
    }

    size_t len = 0;
    char *text = daw_file_bytes(path, MAX, &len, "a test", err, sizeof err);

    CHECK(count <= MAX ? text && len == count : !text);
    free(text);
  }

  remove(path);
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
  char dir[] = "/tmp/daw-outside-XXXXXX";
  char err[256];
  char warn[512];
  char text[1024];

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
    DAW_PROJECT *project =
        daw_project_parse(text, dir, 0, err, sizeof err, warn, sizeof warn);
    const DAW_BRIDGE_DATA *data =
        project ? project->tracks[0]->chain.devices[0]->data : NULL;

    CHECK(data && !data->state && strstr(warn, "outside the project"));
    daw_project_free(project);
  }

  daw_device_type_remove(&type);
  rmdir(dir);
}

/* quit with unsaved changes: the autosave moved, not gone */
static void test_autosave_keep(void) {
  char tmp[] = "/tmp/daw-keep-XXXXXX";
  char path[64];
  char kept[64];

  if (!mkdtemp(tmp)) {
    return;
  }

  snprintf(path, sizeof path, "%s/a.json", tmp);
  snprintf(kept, sizeof kept, "%s/a.kept.json", tmp);
  put_file(tmp, "a.json", "{}");
  daw_autosave_keep(path);
  struct stat file_info;
  CHECK(stat(path, &file_info) && !stat(kept, &file_info));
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
