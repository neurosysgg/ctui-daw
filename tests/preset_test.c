/* Presets (d2g, import/preset.h): a device's knobs and a whole rack --
 * chains, zones, mixers, nested racks, macros and their mappings --
 * written and read back to the same values; a drum kit's pads loading
 * their folder again (once); what's refused leaving the chain as it was;
 * the files. */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/control.h"
#include "engine/effects/multiband.h"
#include "import/folder.h"
#include "import/preset.h"
#include "ui/layout.h"
#include "wav_fixture.h"

#define RATE 48000

/* a and b the same device: type, every parameter to the bit, bypass,
 * keymap, chains (zones, mixers) and macro mappings (by path) */
static int same_device(const DAW_DEVICE *a, const DAW_DEVICE *b);

static int same_chain(const DAW_CHAIN *a, const DAW_CHAIN *b) {
  if (strcmp(a->name, b->name) || a->n_devices != b->n_devices ||
      a->mixer.volume != b->mixer.volume || a->mixer.pan != b->mixer.pan ||
      a->mixer.mute != b->mixer.mute || a->mixer.solo != b->mixer.solo ||
      a->key_lo != b->key_lo || a->key_hi != b->key_hi ||
      a->vel_lo != b->vel_lo || a->vel_hi != b->vel_hi ||
      a->sel_lo != b->sel_lo || a->sel_hi != b->sel_hi ||
      a->play_note != b->play_note || a->choke != b->choke) {
    return 0;
  }

  for (size_t i = 0; i < a->n_devices; i++) {
    if (!same_device(a->devices[i], b->devices[i])) {
      return 0;
    }
  }

  return 1;
}

/* the device with id inside rack as chain / device indices, flattened
 * into a number (each index < 16) for comparing; -1 not inside */
static long where(const DAW_DEVICE *rack, uint32_t id) {
  if (rack->id == id) {
    return 0;
  }

  for (size_t k = 0; k < rack->n_chains; k++) {
    for (size_t i = 0; i < rack->chains[k]->n_devices; i++) {
      const DAW_DEVICE *device = rack->chains[k]->devices[i];
      long w = device->id == id ? 0 : where(device, id);

      if (w >= 0) {
        return 1 + (long)k * 16 + (long)i + w * 256;
      }
    }
  }

  return -1;
}

static int same_device(const DAW_DEVICE *a, const DAW_DEVICE *b) {
  if (a->type != b->type || a->bypass != b->bypass || a->data != b->data ||
      a->n_chains != b->n_chains || a->n_maps != b->n_maps) {
    return 0;
  }

  for (uint32_t i = 0; i < a->type->n_params; i++) {
    if (!(a->type->params[i].flags & DAW_PARAM_HIDDEN) &&
        memcmp(&a->params[i], &b->params[i], sizeof(float))) {
      return 0;
    }
  }

  for (size_t k = 0; k < a->n_chains; k++) {
    if (!same_chain(a->chains[k], b->chains[k])) {
      return 0;
    }
  }

  for (size_t count = 0; count < a->n_maps; count++) {
    const DAW_MACRO_MAP *x = &a->maps[count];
    const DAW_MACRO_MAP *y = &b->maps[count];

    if (x->macro != y->macro || x->param != y->param || x->min != y->min ||
        x->max != y->max || where(a, x->device) != where(b, y->device)) {
      return 0;
    }
  }

  return 1;
}

static DAW_DEVICE *reload(DAW_PROJECT *project, const DAW_DEVICE *device,
                          DAW_CHAIN *into) {
  char *text = daw_preset_text(device);
  char err[256];
  DAW_DEVICE *got = text ? daw_preset_build(project, into, into->n_devices,
                                            text, 0, err, sizeof err)
                         : NULL;

  if (!got) {
    printf("    (%s)\n", text ? err : "out of memory");
  }

  free(text);
  return got;
}

static void test_device(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *synth = daw_chain_add(&track->chain, "daw.synth");

  daw_device_set(synth, "cutoff", 1234.5678f);
  daw_device_set(synth, "res", 0.1f); /* no short decimal: %.9g's to the bit */
  daw_device_set(synth, "fm ratio", 3.0f);
  synth->params[daw_param_index(synth->type, "mod wheel")] = 0.7f; /* hidden */
  synth->bypass = 1;
  DAW_TRACK *track_u = daw_track_add(project, "u", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = reload(project, synth, &track_u->chain);

  DAW_TEST_ASSERT(got && same_device(synth, got) && got->id != synth->id,
                  "a synth: every knob to the bit, bypassed, a new id");
  DAW_TEST_ASSERT(
      got && got->params[daw_param_index(synth->type, "mod wheel")] == 0.0f,
      "the hidden mod wheel not saved: at its default");
  char type[32];
  char *text = daw_preset_text(synth);

  DAW_TEST_ASSERT(
      daw_preset_type(text, type, sizeof type) && !strcmp(type, "daw.synth") &&
          strstr(text, "\"9\": 1234.5677,") && strstr(text, "\"10\": 0.1,"),
      "its type read without building it; the cutoff by its id "
      "(9), each value the shortest text of its bits (0.1)");
  free(text);
  /* by id: an unknown id skipped, an unnamed one at its default */
  const char *odd = "{\"ctui-daw\": \"preset\", \"version\": 1, \"device\": "
                    "{\"type\": \"daw.saturator\", \"params\": {\"999\": 5, "
                    "\"x\": 1}}}";
  char err[256];
  DAW_DEVICE *saturator =
      daw_preset_build(project, &track_u->chain, 0, odd, 0, err, sizeof err);

  DAW_TEST_ASSERT(saturator && track_u->chain.devices[0] == saturator &&
                      saturator->params[0] == saturator->type->params[0].def,
                  "unknown ids skipped, the rest at their defaults; built at "
                  "index 0");
  daw_project_free(project);
}

static void test_rack(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *low_chain = daw_rack_add_chain(rack, "low");
  DAW_CHAIN *high_chain = daw_rack_add_chain(rack, "high");

  low_chain->key_hi = 59;
  high_chain->key_lo = 60;
  high_chain->vel_lo = 0.25f;
  high_chain->sel_lo = 10.0f;
  high_chain->sel_hi = 90.0f;
  high_chain->mixer.volume = 0.5f;
  high_chain->mixer.pan = -0.3f;
  high_chain->mixer.mute = 1;
  high_chain->choke = 2;
  high_chain->play_note = 48;
  DAW_DEVICE *synth = daw_chain_add(low_chain, "daw.synth");
  daw_chain_add(high_chain, "daw.synth");
  DAW_DEVICE *fx = daw_chain_add(high_chain, DAW_EFFECT_RACK);
  DAW_DEVICE *eq = daw_chain_add(daw_rack_add_chain(fx, "eq"), "daw.eq8");
  DAW_MACRO_MAP *mapped =
      daw_macro_map(project, rack, 0, synth,
                    (uint32_t)daw_param_index(synth->type, "cutoff"));

  mapped->min = 3000.0f;
  mapped->max = 300.0f;
  daw_macro_map(project, rack, 1, fx, DAW_RACK_MACRO(4));
  daw_macro_map(project, fx, 4, eq,
                (uint32_t)daw_param_index(eq->type, "output"));
  daw_macro_map(project, rack, 7, rack, DAW_RACK_SELECTOR);
  daw_control_move(project, rack, DAW_RACK_MACRO(1), 42.0f, NULL, NULL);
  DAW_TRACK *track_u = daw_track_add(project, "u", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = reload(project, rack, &track_u->chain);
  DAW_TEST_ASSERT(got && same_device(rack, got),
                  "a rack: two chains (zones, mixers, choke, play note), a "
                  "nested rack, four macro mappings -- inverted, onto the "
                  "inner rack's macro, onto its own selector -- all back");
  DAW_DEVICE *in;
  DAW_TEST_ASSERT(got &&
                      daw_macro_of(project, got->chains[1]->devices[1]->id,
                                   DAW_RACK_MACRO(4), &in) &&
                      in == got,
                  "the mappings onto the copy's own devices (by path, not id)");
  daw_project_free(project);
}

static void test_kit(void) {
  char dir[] = "/tmp/daw-preset-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char path[512];
  snprintf(path, sizeof path, "%s/Kick.wav", dir);
  fx_wav(path, RATE, RATE / 4, 60.0, 0.5, -1);
  snprintf(path, sizeof path, "%s/Snare.wav", dir);
  fx_wav(path, RATE, RATE / 4, 180.0, 0.5, -1);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_FOLDER folder;
  char err[256];
  int ok = daw_folder_load(project, dir, 0, &folder, err, sizeof err);
  DAW_TRACK *kit_track = daw_track_add(project, "kit", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack =
      ok ? daw_folder_add_device(&kit_track->chain, &folder) : NULL;
  daw_folder_free(&folder);
  const size_t maps = project->n_keymaps;
  DAW_TRACK *again_track = daw_track_add(project, "again", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = rack ? reload(project, rack, &again_track->chain) : NULL;
  DAW_TEST_ASSERT(got && same_device(rack, got) && project->n_keymaps == maps,
                  "a kit's drum rack: its pads' keymaps the project's own "
                  "again (nothing loaded twice)");
  /* into a project of its own: the folder read again, pad by pad */
  DAW_PROJECT *other = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(other, "kit", DAW_TRACK_MIDI, -1);
  char *text = rack ? daw_preset_text(rack) : NULL;
  DAW_DEVICE *fresh =
      text ? daw_preset_build(other, &track->chain, 0, text, 0, err, sizeof err)
           : NULL;
  const DAW_KEYMAP *data = fresh ? fresh->chains[0]->devices[0]->data : NULL;

  DAW_TEST_ASSERT(
      fresh && fresh->n_chains == 2 && data && data->source == DAW_KEYMAP_KIT &&
          !strcmp(data->name, "Kick") &&
          ((const DAW_KEYMAP *)fresh->chains[1]->devices[0]->data)->n_regions ==
              1,
      "in a new project: the kit's folder loaded, each pad its "
      "own sound (%s)",
      fresh ? "" : err);
  /* the folder gone: refused, the chain as it was */
  snprintf(path, sizeof path, "%s/Kick.wav", dir);
  remove(path);
  snprintf(path, sizeof path, "%s/Snare.wav", dir);
  remove(path);
  DAW_PROJECT *second_project = daw_project_new(RATE);
  DAW_TRACK *other_track =
      daw_track_add(second_project, "kit", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *gone = text
                         ? daw_preset_build(second_project, &other_track->chain,
                                            0, text, 0, err, sizeof err)
                         : NULL;

  DAW_TEST_ASSERT(!gone && other_track->chain.n_devices == 0,
                  "its samples gone: refused (%s), nothing left in the chain",
                  err);
  free(text);
  daw_project_free(second_project);
  daw_project_free(other);
  daw_project_free(project);
  rmdir(dir);
}

static void test_refused(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track->chain, "daw.delay");
  char err[256];

  struct {
    const char *text, *why;
  } bad[] = {
      {"{\"ctui-daw\": \"preset\", \"version\": 1, \"device\": {\"type\": "
       "\"vst.nothing\"}}",
       "\"vst.nothing\": no such device here"},
      {"{\"ctui-daw\": \"preset\", \"version\": 2, \"device\": {}}",
       "a preset from a newer ctui-daw (version 2)"},
      {"{\"ctui-daw\": \"project\", \"device\": {}}", "not a ctui-daw preset"},
      {"{\"ctui-daw\": \"preset\", \"version\": 1, \"device\": {\"type\": "
       "\"daw.instrument_rack\", \"chains\": [{\"devices\": [{\"type\": "
       "\"daw.synth\"}, {\"type\": \"nope\"}]}]}}",
       "\"nope\": no such device here"},
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    DAW_DEVICE *device = daw_preset_build(project, &track->chain, 0,
                                          bad[i].text, 0, err, sizeof err);
    DAW_TEST_ASSERT(!device && !strcmp(err, bad[i].why) &&
                        track->chain.n_devices == 1,
                    "refused: \"%s\", the chain as it was", err);
  }

  DAW_TEST_ASSERT(!daw_preset_build(project, &track->chain, 0,
                                    "{\"ctui-daw\": ", 0, err, sizeof err) &&
                      !strncmp(err, "not a preset: ", 14),
                  "broken JSON: \"%s\"", err);
  daw_project_free(project);
}

static void test_files(void) {
  char dir[] = "/tmp/daw-presets-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char data[600];
  char want[700];
  char where[600];

  snprintf(data, sizeof data, "%s/share", dir);
  setenv("XDG_DATA_HOME", data, 1);
  snprintf(want, sizeof want, "%s/ctui-daw/presets", data);
  DAW_TEST_ASSERT(daw_preset_dir(where, sizeof where) && !strcmp(where, want),
                  "the folder: $XDG_DATA_HOME/ctui-daw/presets");
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *reverb = daw_chain_add(&track->chain, "daw.reverb");
  reverb->params[0] = 0.25f;
  char path[1024];
  char err[256];
  int ok = daw_preset_save(reverb, where, "../Big/Hall", path, sizeof path, err,
                           sizeof err);

  snprintf(want, sizeof want, "%s/ctui-daw/presets/daw.reverb/-Big-Hall.json",
           data);
  DAW_TEST_ASSERT(ok && !strcmp(path, want),
                  "saved under its type's folder, made; the name one file's "
                  "(slashes, a leading dot gone)");
  char *text = ok ? daw_preset_read(path, err, sizeof err) : NULL;
  DAW_DEVICE *got = text ? daw_preset_build(project, &track->chain, 1, text, 0,
                                            err, sizeof err)
                         : NULL;

  DAW_TEST_ASSERT(got && same_device(reverb, got), "read back the same");
  free(text);
  DAW_TEST_ASSERT(
      !daw_preset_save(reverb, where, "..", path, sizeof path, err, sizeof err),
      "no name: refused (%s)", err);
  daw_project_free(project);
  DAW_TEST_ASSERT(daw_test_rm_rf(dir) == 0, "(cleaned up)");
}

/* folding (d10a): a folded device and its folded groups saved by name
 * and read back; a file without them gets what the type starts folded
 * (FM's unused sections), one with them as it says, even empty; a band
 * display's band picked, a rack's list and knobs */
static void test_folds(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *lead_track = daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *fm = daw_chain_add(&lead_track->chain, "daw.fm");
  const uint32_t first = fm->folded_groups;

  fm->folded = 1;
  fm->folded_groups = 1u << 1 | 1u << 8; /* B, Voice */
  DAW_DEVICE *got = reload(project, fm, &lead_track->chain);

  DAW_TEST_ASSERT(got && got->folded &&
                      got->folded_groups == (1u << 1 | 1u << 8),
                  "folded, B and Voice folded: read back");
  fm->folded = 0;
  fm->folded_groups = 0;
  got = reload(project, fm, &lead_track->chain);
  DAW_TEST_ASSERT(got && !got->folded && got->folded_groups == 0,
                  "every section open: written empty, read back open");
  char err[256];

  got = daw_preset_build(
      project, &lead_track->chain, lead_track->chain.n_devices,
      "{\"ctui-daw\": \"preset\", \"device\": {\"type\": \"daw.fm\"}}", 0, err,
      sizeof err);
  DAW_TEST_ASSERT(got && !got->folded && got->folded_groups == first && first,
                  "none said: the type's start (%#x)", first);
  got =
      daw_preset_build(project, &lead_track->chain, lead_track->chain.n_devices,
                       "{\"ctui-daw\": \"preset\", \"device\": "
                       "{\"type\": \"daw.fm\", \"params\": {\"145\": 0}}}",
                       0, err, sizeof err);
  DAW_TEST_ASSERT(got && !(got->folded_groups & (1u << 1)) &&
                      (got->folded_groups & (1u << 2)),
                  "B at 0 dB: B open, C still folded");
  DAW_DEVICE *eq = daw_chain_add(&lead_track->chain, "daw.eq8");
  char *text = daw_preset_text(eq);
  DAW_TEST_ASSERT(text && !strstr(text, "fold") && !strstr(text, "rack_view") &&
                      !strstr(text, "\"band\""),
                  "a device with nothing folded and no start: no fields");
  /* a band display's band picked (g2): read back; the low one unsaid */
  DAW_DEVICE *mbdynamics = daw_chain_add(&lead_track->chain, "daw.mbdynamics");

  mbdynamics->band = 2;
  got = reload(project, mbdynamics, &lead_track->chain);
  DAW_TEST_ASSERT(got && got->band == 2, "its third band picked: read back");
  /* a rack's list and knobs shown or hidden: read back; neither said, as
   * its contents say */
  DAW_DEVICE *rack = daw_chain_add(&lead_track->chain, DAW_EFFECT_RACK);

  daw_rack_add_chain(rack, "c");
  rack->show_list = 1;
  rack->show_knobs = -1;
  got = reload(project, rack, &lead_track->chain);
  DAW_TEST_ASSERT(got && got->show_list == 1 && got->show_knobs == -1 &&
                      daw_ui_rack_list(got) && !daw_ui_rack_knobs(got),
                  "its list shown, its knobs hidden: read back");
  rack->show_list = 0;
  rack->show_knobs = 1;
  got = reload(project, rack, &lead_track->chain);
  DAW_TEST_ASSERT(got && got->show_list == 0 && got->show_knobs == 1 &&
                      !daw_ui_rack_list(got) && daw_ui_rack_knobs(got),
                  "the knobs alone said: the list as one chain says (hidden)");
  free(text);
  daw_project_free(project);
}

/* presets/daw.multiband/3-Band Squash.json (d10c): builds, every parameter it
 * names known and in range (none clamped); it lifts a quiet noise and
 * holds a loud one under where it came in (+12 dB at most) */
static void test_ott(void) {
  char err[256];
  char type[64];
  char *text = daw_preset_read("../presets/daw.multiband/3-Band Squash.json",
                               err, sizeof err);

  DAW_TEST_ASSERT(text && daw_preset_type(text, type, sizeof type) &&
                      !strcmp(type, "daw.multiband"),
                  "3-Band Squash: a daw.multiband preset");
  if (!text) {
    return;
  }

  /* its params' lines, "id": value (the file's one per line) */
  int known = 0;
  int in_range = 1;
  int lines = 0;

  for (const char *found = strstr(text, "\"params\"");
       found && (found = strchr(found, '\n')); found++) {
    unsigned id;
    float value;

    if (sscanf(found, " \"%u\": %f", &id, &value) != 2) {
      continue;
    }

    lines++;
    const int idx = daw_param_by_id(&daw_multiband_type, id);

    known += idx >= 0;
    in_range &= idx >= 0 && daw_param_clamp(&daw_multiband_type.params[idx],
                                            value) == value;
  }

  known = lines > 20 && known == lines;
  DAW_TEST_ASSERT(known && in_range, "every parameter known, none clamped");
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *device =
      daw_preset_build(project, &track->chain, 0, text, 0, err, sizeof err);

  free(text);
  DAW_TEST_ASSERT(device != NULL, "built (%s)", device ? "ok" : err);

  if (!device) {
    daw_project_free(project);
    return;
  }

  const DAW_DEVICE_TYPE *device_type = &daw_multiband_type;
  double gain[2];

  for (int k = 0; k < 2; k++) {
    DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, NULL, NULL, NULL, NULL};
    void *state = calloc(1, device_type->size(&setup));

    device_type->init(state, &setup, NULL);
    for (uint32_t i = 0; i < device_type->n_params; i++) {
      device_type->set_param(state, i, device->params[i]);
    }

    static float x[2 * RATE];
    uint32_t seed = 5;
    const float amp = k ? 0.5f : 0.005f;
    double in = 0.0;
    double out = 0.0;

    for (int i = 0; i < 2 * RATE; i++) {
      seed ^= seed << 13;
      seed ^= seed >> 17;
      seed ^= seed << 5;
      x[i] = amp * (float)(int32_t)seed / 2147483648.0f;
      in += i >= RATE ? (double)x[i] * x[i] : 0.0;
    }

    for (int at = 0; at < RATE; at += 512) {
      const uint32_t key_count = RATE - at < 512 ? (uint32_t)(RATE - at) : 512;
      DAW_BUS bi = {x + 2 * at, 2, 1, 0};
      DAW_BUS bo = {x + 2 * at, 2, 1, 0};
      DAW_PROCESS proc = {x + 2 * at, key_count, NULL, 0,    NULL, 0, NULL, &bi,
                          1,          &bo,       1,    NULL, NULL, 0, NULL};

      device_type->process(state, &proc);
    }

    for (int i = RATE; i < 2 * RATE; i++) {
      out += (double)x[i] * x[i];
    }

    gain[k] = 10.0 * log10(out / in);
    free(state);
  }

  DAW_TEST_ASSERT(
      gain[0] > 15.0 && gain[1] < 12.0 && gain[1] > -12.0 && isfinite(gain[1]),
      "noise at -46 dBFS lifted %+.1f dB, at -6 %+.1f dB", gain[0], gain[1]);
  daw_project_free(project);
}

int main(void) {
  test_device();
  test_folds();
  test_ott();
  test_rack();
  test_kit();
  test_refused();
  test_files();

  return daw_test_summary();
}
