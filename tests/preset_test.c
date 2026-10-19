/* Presets (d2g, import/preset.h): a device's knobs and a whole rack --
 * chains, zones, mixers, nested racks, macros and their mappings --
 * written and read back to the same values; a drum kit's pads loading
 * their folder again (once); what's refused leaving the chain as it was;
 * the files. */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/control.h"
#include "import/folder.h"
#include "import/preset.h"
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
      const DAW_DEVICE *d = rack->chains[k]->devices[i];
      long w = d->id == id ? 0 : where(d, id);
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
  for (size_t m = 0; m < a->n_maps; m++) {
    const DAW_MACRO_MAP *x = &a->maps[m], *y = &b->maps[m];
    if (x->macro != y->macro || x->param != y->param || x->min != y->min ||
        x->max != y->max || where(a, x->device) != where(b, y->device)) {
      return 0;
    }
  }
  return 1;
}

static DAW_DEVICE *reload(DAW_PROJECT *p, const DAW_DEVICE *d,
                          DAW_CHAIN *into) {
  char *text = daw_preset_text(d);
  char err[256];
  DAW_DEVICE *got = text ? daw_preset_build(p, into, into->n_devices, text, 0,
                                            err, sizeof err)
                         : NULL;
  if (!got) {
    printf("    (%s)\n", text ? err : "out of memory");
  }
  free(text);
  return got;
}

static void test_device(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *syn = daw_chain_add(&t->chain, "daw.synth");
  daw_device_set(syn, "cutoff", 1234.5678f);
  daw_device_set(syn, "res", 0.1f); /* no short decimal: %.9g's to the bit */
  daw_device_set(syn, "fm ratio", 3.0f);
  syn->params[daw_param_index(syn->type, "mod wheel")] = 0.7f; /* hidden */
  syn->bypass = 1;
  DAW_TRACK *u = daw_track_add(p, "u", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = reload(p, syn, &u->chain);
  DAW_TEST_ASSERT(got && same_device(syn, got) && got->id != syn->id,
                  "a synth: every knob to the bit, bypassed, a new id");
  DAW_TEST_ASSERT(got && got->params[daw_param_index(syn->type, "mod wheel")] ==
                             0.0f,
                  "the hidden mod wheel not saved: at its default");
  char type[32];
  char *text = daw_preset_text(syn);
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
  DAW_DEVICE *sat = daw_preset_build(p, &u->chain, 0, odd, 0, err, sizeof err);
  DAW_TEST_ASSERT(sat && u->chain.devices[0] == sat &&
                      sat->params[0] == sat->type->params[0].def,
                  "unknown ids skipped, the rest at their defaults; built at "
                  "index 0");
  daw_project_free(p);
}

static void test_rack(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&t->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *a = daw_rack_add_chain(rack, "low");
  DAW_CHAIN *b = daw_rack_add_chain(rack, "high");
  a->key_hi = 59;
  b->key_lo = 60;
  b->vel_lo = 0.25f;
  b->sel_lo = 10.0f;
  b->sel_hi = 90.0f;
  b->mixer.volume = 0.5f;
  b->mixer.pan = -0.3f;
  b->mixer.mute = 1;
  b->choke = 2;
  b->play_note = 48;
  DAW_DEVICE *s1 = daw_chain_add(a, "daw.synth");
  daw_chain_add(b, "daw.synth");
  DAW_DEVICE *fx = daw_chain_add(b, DAW_EFFECT_RACK);
  DAW_DEVICE *eq = daw_chain_add(daw_rack_add_chain(fx, "eq"), "daw.eq8");
  DAW_MACRO_MAP *m = daw_macro_map(
      p, rack, 0, s1, (uint32_t)daw_param_index(s1->type, "cutoff"));
  m->min = 3000.0f;
  m->max = 300.0f;
  daw_macro_map(p, rack, 1, fx, DAW_RACK_MACRO(4));
  daw_macro_map(p, fx, 4, eq, (uint32_t)daw_param_index(eq->type, "output"));
  daw_macro_map(p, rack, 7, rack, DAW_RACK_SELECTOR);
  daw_control_move(p, rack, DAW_RACK_MACRO(1), 42.0f, NULL, NULL);
  DAW_TRACK *u = daw_track_add(p, "u", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = reload(p, rack, &u->chain);
  DAW_TEST_ASSERT(got && same_device(rack, got),
                  "a rack: two chains (zones, mixers, choke, play note), a "
                  "nested rack, four macro mappings -- inverted, onto the "
                  "inner rack's macro, onto its own selector -- all back");
  DAW_DEVICE *in;
  DAW_TEST_ASSERT(got &&
                      daw_macro_of(p, got->chains[1]->devices[1]->id,
                                   DAW_RACK_MACRO(4), &in) &&
                      in == got,
                  "the mappings onto the copy's own devices (by path, not id)");
  daw_project_free(p);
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
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_FOLDER f;
  char err[256];
  int ok = daw_folder_load(p, dir, 0, &f, err, sizeof err);
  DAW_TRACK *t = daw_track_add(p, "kit", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = ok ? daw_folder_add_device(&t->chain, &f) : NULL;
  daw_folder_free(&f);
  const size_t maps = p->n_keymaps;
  DAW_TRACK *u = daw_track_add(p, "again", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *got = rack ? reload(p, rack, &u->chain) : NULL;
  DAW_TEST_ASSERT(got && same_device(rack, got) && p->n_keymaps == maps,
                  "a kit's drum rack: its pads' keymaps the project's own "
                  "again (nothing loaded twice)");
  /* into a project of its own: the folder read again, pad by pad */
  DAW_PROJECT *q = daw_project_new(RATE);
  DAW_TRACK *w = daw_track_add(q, "kit", DAW_TRACK_MIDI, -1);
  char *text = rack ? daw_preset_text(rack) : NULL;
  DAW_DEVICE *fresh =
      text ? daw_preset_build(q, &w->chain, 0, text, 0, err, sizeof err) : NULL;
  const DAW_KEYMAP *k0 = fresh ? fresh->chains[0]->devices[0]->data : NULL;
  DAW_TEST_ASSERT(
      fresh && fresh->n_chains == 2 && k0 && k0->source == DAW_KEYMAP_KIT &&
          !strcmp(k0->name, "Kick") &&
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
  DAW_PROJECT *r = daw_project_new(RATE);
  DAW_TRACK *x = daw_track_add(r, "kit", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *gone =
      text ? daw_preset_build(r, &x->chain, 0, text, 0, err, sizeof err) : NULL;
  DAW_TEST_ASSERT(!gone && x->chain.n_devices == 0,
                  "its samples gone: refused (%s), nothing left in the chain",
                  err);
  free(text);
  daw_project_free(r);
  daw_project_free(q);
  daw_project_free(p);
  rmdir(dir);
}

static void test_refused(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "daw.delay");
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
    DAW_DEVICE *d =
        daw_preset_build(p, &t->chain, 0, bad[i].text, 0, err, sizeof err);
    DAW_TEST_ASSERT(!d && !strcmp(err, bad[i].why) && t->chain.n_devices == 1,
                    "refused: \"%s\", the chain as it was", err);
  }
  DAW_TEST_ASSERT(!daw_preset_build(p, &t->chain, 0, "{\"ctui-daw\": ", 0, err,
                                    sizeof err) &&
                      !strncmp(err, "not a preset: ", 14),
                  "broken JSON: \"%s\"", err);
  daw_project_free(p);
}

static void test_files(void) {
  char dir[] = "/tmp/daw-presets-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }
  char data[600], want[700], where[600];
  snprintf(data, sizeof data, "%s/share", dir);
  setenv("XDG_DATA_HOME", data, 1);
  snprintf(want, sizeof want, "%s/ctui-daw/presets", data);
  DAW_TEST_ASSERT(daw_preset_dir(where, sizeof where) && !strcmp(where, want),
                  "the folder: $XDG_DATA_HOME/ctui-daw/presets");
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.reverb");
  d->params[0] = 0.25f;
  char path[1024], err[256];
  int ok = daw_preset_save(d, where, "../Big/Hall", path, sizeof path, err,
                           sizeof err);
  snprintf(want, sizeof want, "%s/ctui-daw/presets/daw.reverb/-Big-Hall.json",
           data);
  DAW_TEST_ASSERT(ok && !strcmp(path, want),
                  "saved under its type's folder, made; the name one file's "
                  "(slashes, a leading dot gone)");
  char *text = ok ? daw_preset_read(path, err, sizeof err) : NULL;
  DAW_DEVICE *got =
      text ? daw_preset_build(p, &t->chain, 1, text, 0, err, sizeof err) : NULL;
  DAW_TEST_ASSERT(got && same_device(d, got), "read back the same");
  free(text);
  DAW_TEST_ASSERT(
      !daw_preset_save(d, where, "..", path, sizeof path, err, sizeof err),
      "no name: refused (%s)", err);
  daw_project_free(p);
  char cmd[700];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  DAW_TEST_ASSERT(system(cmd) == 0, "(cleaned up)");
}

/* folding (d10a): a folded device and its folded groups saved by name
 * and read back; a file without them gets what the type starts folded
 * (FM's unused sections), one with them as it says, even empty */
static void test_folds(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *fm = daw_chain_add(&t->chain, "daw.fm");
  const uint32_t first = fm->folded_groups;
  fm->folded = 1;
  fm->folded_groups = 1u << 1 | 1u << 8; /* B, Voice */
  DAW_DEVICE *got = reload(p, fm, &t->chain);
  DAW_TEST_ASSERT(got && got->folded &&
                      got->folded_groups == (1u << 1 | 1u << 8),
                  "folded, B and Voice folded: read back");
  fm->folded = 0;
  fm->folded_groups = 0;
  got = reload(p, fm, &t->chain);
  DAW_TEST_ASSERT(got && !got->folded && got->folded_groups == 0,
                  "every section open: written empty, read back open");
  char err[256];
  got = daw_preset_build(
      p, &t->chain, t->chain.n_devices,
      "{\"ctui-daw\": \"preset\", \"device\": {\"type\": \"daw.fm\"}}", 0, err,
      sizeof err);
  DAW_TEST_ASSERT(got && !got->folded && got->folded_groups == first && first,
                  "none said: the type's start (%#x)", first);
  got = daw_preset_build(p, &t->chain, t->chain.n_devices,
                         "{\"ctui-daw\": \"preset\", \"device\": "
                         "{\"type\": \"daw.fm\", \"params\": {\"145\": 0}}}",
                         0, err, sizeof err);
  DAW_TEST_ASSERT(got && !(got->folded_groups & (1u << 1)) &&
                      (got->folded_groups & (1u << 2)),
                  "B at 0 dB: B open, C still folded");
  DAW_DEVICE *eq = daw_chain_add(&t->chain, "daw.eq8");
  char *text = daw_preset_text(eq);
  DAW_TEST_ASSERT(text && !strstr(text, "fold"),
                  "a device with nothing folded and no start: no fields");
  free(text);
  daw_project_free(p);
}

int main(void) {
  test_device();
  test_folds();
  test_rack();
  test_kit();
  test_refused();
  test_files();
  return daw_test_summary();
}
